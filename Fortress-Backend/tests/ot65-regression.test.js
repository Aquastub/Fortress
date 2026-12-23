const {test} = require('node:test');
const assert = require('node:assert/strict');
const {getItem,getTable,generateAttributes} = require('../src/util/gameData');
const {sacrificeXp} = require('../src/util/sacrificeXp');
const {price} = require('../src/util/homebaseCosts');
const {ammoAsset} = require('../src/util/ammoAssets');
const {rollSchematic,resourcePack} = require('../src/util/packLoot');
const Wrapper = require('../src/util/ProfileWrapper');
const {charge,parseCosts} = require('../src/util/buildCosts');
const Profile = require('../src/model/profile');
const ot65 = require('../src/routes/ot65');
const accountId = 'a'.repeat(32);
function profile(items={},stats={}) {return {items, stats:{attributes:{limbo_starter_stock_v4:true,...stats}},rvn:1,commandRevision:1,markModified(){},async save(){this.saved=(this.saved||0)+1;}};}
function item(templateId,quantity=1,attributes={}) {return {templateId,quantity,attributes:{level:1,...attributes}};}
function response(){return {code:200,status(n){this.code=n;return this;},json(x){this.body=x;return this;},type(){return this;},send(x){this.body=x;return this;}};}
async function mcp(name,p,body){const req={body,mcp:{profileChanges:[]},mcpError(x){throw Error(x);}};const res=response();await require('../src/routes/mcp/client/'+name).handle(req,res,p);return {req,res};}
const routes = {};
ot65({get:(p,h)=>routes['GET '+p]=h,post:(p,h)=>routes['POST '+p]=h,put:(p,h)=>routes['PUT '+p]=h});
async function route(method,path,p,body={},theater=profile()){
    const old = Profile.findOne;
    Profile.findOne = async q=>q.profileId==='theater0'?theater:p;
    try {const res=response();await routes[method+' /fortnite/api/game/v2/ot65/'+path]({body,params:{accountId},socket:{remoteAddress:'127.0.0.1'}},res);return res;}
    finally {Profile.findOne=old;}
}
test('original sacrifice table awards 250 XP to an unlevelled common survivor',async()=>{
    assert.equal(sacrificeXp('Worker.workerbasic_t01',1),250);
    const p=profile({w:item('Worker.workerbasic_t01')});const {res}=await mcp('RetireHero',p,{heroId:'w'});assert.equal(res.code,200);assert.equal(p.items.w,undefined);assert.equal(new Wrapper(p).getQuantity('AccountResource.personnelxp'),250);assert.equal(p.saved,1);
});
test('schematic recycling grants exact original curve reward',async()=>{
    const template='Schematic.trap_wall_darts_wood_t02';assert.equal(sacrificeXp(template,1),250);assert.equal(sacrificeXp(template,2),340);
    const p=profile({s:item(template,1,{level:2})});const {res}=await mcp('RecycleItem',p,{targetItemId:'s'});assert.equal(res.code,200);assert.equal(p.items.s,undefined);assert.equal(new Wrapper(p).getQuantity('AccountResource.schematicxp'),340);
});
test('physical trap with matching schematic earns XP',async()=>{
    const template='Trap.trap_wall_launcher_t02';const expected=sacrificeXp(template,1);assert.ok(expected>0);const p=profile({s:item(template,2)});const {res}=await mcp('RecycleItem',p,{targetItemId:'s'});assert.equal(res.code,200);assert.equal(p.items.s.quantity,1);assert.equal(new Wrapper(p).getQuantity('AccountResource.schematicxp'),expected);
});
test('Military HQ costs 200 gold, 200 parts and one hero plan',async()=>{
    const p=profile({hq:item('MyFortBuilding.Building_MilitaryHQ',1,{level:0,buildingState:'CanBuild'}),gold:item('AccountResource.poweritemdata',500),parts:item('AccountResource.manufacturingpartsitemdata',500),plan:item('AccountResource.constructionplans_class')});
    const {res}=await mcp('CreateBuilding',p,{templateId:p.items.hq.templateId});assert.equal(res.code,200);assert.equal(p.items.hq.attributes.level,1);assert.equal(p.items.gold.quantity,300);assert.equal(p.items.parts.quantity,300);assert.equal(p.items.plan,undefined);
});
test('Command Center upgrade validates all three costs before any mutation',async()=>{
    const p=profile({cc:item('MyFortBuilding.Building_CommandCenter',1,{buildingState:'Idle'}),gold:item('AccountResource.poweritemdata',4000),parts:item('AccountResource.manufacturingpartsitemdata',4000)});
    assert.equal((await mcp('UpgradeBuilding',p,{buildingId:'cc'})).res.code,400);assert.equal(p.items.gold.quantity,4000);assert.equal(p.items.cc.attributes.level,1);
    p.items.plan=item('AccountResource.constructionplans_commandcenter');assert.equal((await mcp('UpgradeBuilding',p,{buildingId:'cc'})).res.code,200);assert.equal(p.items.cc.attributes.level,2);assert.equal(p.items.gold,undefined);assert.equal(p.items.parts,undefined);assert.equal(p.items.plan,undefined);
});
test('worker upgrade spends personnel XP rather than creating free XP',async()=>{
    const p=profile({w:item('Worker.workerbasic_t01'),xp:item('AccountResource.personnelxp',100)});assert.equal((await mcp('UpgradeWorker',p,{targetWorkerId:'w'})).res.code,200);assert.equal(p.items.w.attributes.level,2);assert.equal(p.items.xp,undefined);
});
test('existing exactly-10 backend build debit works; native placement not tested',()=>{
    for (const [shape,material] of [['Wall','Wood'],['Floor','Stone'],['Stairs','Metal'],['Pyramid','Wood']]) {const p=profile({m:item(`Resource.${material}ItemData`,10)});assert.ok(charge(p,parseCosts([`${shape}_${material}`]).debits));assert.equal(p.items.m,undefined);}
});
test('resource reward pack grants gold, not weapons',async()=>{
    const p=profile({pack:item('CardPack.zonecardpack_resources_power_t01')});const {res,req}=await mcp('OpenCardPack',p,{cardPackItemId:'pack'});assert.equal(res.code,200);assert.equal(p.items.pack,undefined);assert.equal(new Wrapper(p).getQuantity('AccountResource.poweritemdata'),250);assert.equal(req.mcp.notifications[0].lootGranted.persistentItems.length,1);
});
test('rarity weighting lowers high rarity frequency',()=>{
    let x=12345;const rnd=()=>((x=(Math.imul(x,1664525)+1013904223)>>>0)/2**32);let high=0;for(let i=0;i<2000;i++){const r=rollSchematic(rnd).Properties.Rarity||'';if(/Legendary|Badass|Epic/.test(r))high++;}assert.ok(high<100,`high rarity count ${high}`);
});
test('hero gadget loadout is persisted and emitted as a real item name',async()=>{
    const g=getItem('Gadget.gadget_airstrike')||require('../src/util/gameData').getAllItems('Gadget')[0];assert.ok(g);const p=profile({h:item('Hero.class_commando'),g:item(g.templateId)},{defaultHeroId:'h'});const {res,req}=await mcp('SetModeLoadout',p,{heroId:'h',heroModeLoadout:{loadoutName:'PvE',selectedGadgets:[{itemId:'g'}]}});assert.equal(res.code,200);assert.equal(req.mcp.profileChanges[0].changeType,'itemAttrChanged');const r=await route('GET','loadout/:accountId',p);assert.match(r.body,new RegExp('gadget_slot 0 '+g.Name));assert.doesNotMatch(r.body,/BluGloWorldItemData/);
});
test('native ammo asset is resolved from the original ammo recipe',async()=>{
    assert.equal(ammoAsset('Ammo.ammodatabulletsmedium'),'AmmoDataBulletsMedium');const p=profile({ammo:item('Ammo.ammodatabulletsmedium',32)});const r=await route('GET','loadout/:accountId',p);assert.match(r.body,/AmmoDataBulletsMedium\.AmmoDataBulletsMedium 32/);
});
test('4996-entry native inventory report accepted and persisted',async()=>{
    const p=profile({ammo:item('Ammo.ammodatabulletsmedium',10)});const theater=profile();const materials=Array.from({length:4996},()=>({path:'/Game/Weapons/AmmoItemData/AmmoDataBulletsMedium.AmmoDataBulletsMedium',delta:0}));materials[0].delta=5;const r=await route('POST','zone/leave',p,{accountId,materials,backpack:[{path:'/Game/Weapons/WeaponItemData/Foo.Foo',count:1,slot:2}]},theater);assert.equal(r.code,200);assert.equal(new Wrapper(p).getQuantity('Ammo.ammodatabulletsmedium'),15);assert.equal(Object.keys(theater.items).length,1);assert.equal(p.saved,1);assert.equal(theater.saved,1);
});
test('harvest loadout no longer always forces tier four',async()=>{
    const p=profile({},{limbo_outposts:{1:{Outpost_HarvestingOptimizer:2}}});const r=await route('GET','loadout/:accountId',p);assert.match(r.body,/harvest 2\n/);
});
test('original filler quest accepts alternative mission difficulty and grants its historical resources',async()=>{
    const q='Quest.outpost_filler_stonewood_d1';const p=profile({quest:item(q,1,generateAttributes(q))});const quests=require('../src/util/quests');assert.ok(quests.advanceObjectives(p,[{statName:'complete_pve01_diff2',count:1},{statName:'complete_pve01_diff3',count:1}],false));assert.equal(p.items.quest.attributes.quest_state,'Completed');const {res}=await mcp('ClaimQuestReward',p,{questId:'quest'});assert.equal(res.code,200);assert.equal(new Wrapper(p).getQuantity('AccountResource.poweritemdata'),500);assert.equal(new Wrapper(p).getQuantity('AccountResource.manufacturingpartsitemdata'),500);assert.equal(p.items.quest.attributes.quest_state,'Claimed');assert.equal((await mcp('ClaimQuestReward',p,{questId:'quest'})).res.code,400);
});
test('completed higher defense establishes matching persistent shield level',async()=>{
    const p=profile({q:item('Quest.outpostquest_t1_l3',1,{quest_state:'Completed'})},{limbo_outposts:{1:{Outpost_StormShield:0}}});const o=require('../src/util/outposts');assert.ok(o.syncCompletedOutposts(p));assert.equal(p.stats.attributes.limbo_outposts[1].Outpost_StormShield,3);assert.equal(o.syncCompletedOutposts(p),false);const r=await route('GET','loadout/:accountId',p);assert.match(r.body,/structure 1 Outpost_StormShield 3/);
});
test('mission failure grants nothing; victory grants known actual profile rewards',async()=>{
    const w=require('../common/world_info.json');const t=w.missions[0];const m=t.availableMissions.find(m=>m.missionRewards?.items?.some(i=>ot65.profileItemOf(i.itemType)&&getItem(ot65.profileItemOf(i.itemType))));assert.ok(m);const p=profile();const base={accountId,theaterId:t.theaterId,missionGuid:m.missionGuid};const fail=await route('POST','mission/end',p,{...base,victory:false});assert.deepEqual(fail.body.granted,[]);assert.equal(Object.keys(p.items).length,0);const win=await route('POST','mission/end',p,{...base,victory:true});assert.equal(win.code,200);assert.ok(win.body.granted.length>0);for(const reward of win.body.granted)assert.ok(new Wrapper(p).getQuantity(reward.templateId)>=reward.quantity);
});

test('native material snapshots are idempotent and preserve newly acquired ammo, exact zero and an empty saved backpack',async()=>{
    const p=profile({ammo:item('Ammo.ammodatabulletsmedium',10)}), theater=profile();
    const med='/Game/Weapons/AmmoItemData/AmmoDataBulletsMedium.AmmoDataBulletsMedium';
    const light='/Game/Weapons/AmmoItemData/AmmoDataBulletsLight.AmmoDataBulletsLight';
    const body={accountId,backpack:[],materialCounts:[{path:med,count:0},{path:light,count:13}]};
    for(let i=0;i<2;i++) assert.equal((await route('POST','zone/leave',p,body,theater)).code,200);
    assert.equal(new Wrapper(p).getQuantity('Ammo.ammodatabulletsmedium'),0);
    assert.equal(new Wrapper(p).getQuantity('Ammo.ammodatabulletslight'),13);
    const loaded=await route('GET','loadout/:accountId',p,{},theater);
    assert.match(loaded.body,/backpack_saved 1/);
    assert.doesNotMatch(loaded.body,/AmmoDataBulletsMedium\.AmmoDataBulletsMedium [1-9]/);
    assert.match(loaded.body,/AmmoDataBulletsLight\.AmmoDataBulletsLight 13/);
});
test('duplicate material stacks consolidate and storage above 999 is retained through snapshot saves',async()=>{
    const p=profile({a:item('Ammo.ammodatabulletsmedium',700),b:item('Ammo.ammodatabulletsmedium',600)}), theater=profile();
    const path='/Game/Weapons/AmmoItemData/AmmoDataBulletsMedium.AmmoDataBulletsMedium';
    const loaded=await route('GET','loadout/:accountId',p,{},theater);
    assert.equal(loaded.body.split('\n').filter(l=>l===`item ${path} 999`).length,1);
    assert.match(loaded.body,new RegExp(`reserve ${path} 301`));
    assert.equal((await route('POST','zone/leave',p,{accountId,backpack:[],materialCounts:[{path,count:301+989}]},theater)).code,200);
    assert.equal(new Wrapper(p).getQuantity('Ammo.ammodatabulletsmedium'),1290);
});
test('invalid or duplicate snapshots are refused without modifying inventory',async()=>{
    const p=profile({ammo:item('Ammo.ammodatabulletsmedium',10)}), theater=profile();
    const path='/Game/Weapons/AmmoItemData/AmmoDataBulletsMedium.AmmoDataBulletsMedium';
    for(const materialCounts of [[{path,count:-1}],[{path,count:1},{path,count:2}],[{path:'/Game/Loot/ResourcePickups/Bogus.Bogus',count:1}]]) {
        assert.equal((await route('POST','zone/leave',p,{accountId,backpack:[],materialCounts},theater)).code,400);
    }
    assert.equal(new Wrapper(p).getQuantity('Ammo.ammodatabulletsmedium'),10);
    assert.equal(p.saved,undefined);
});
test('repeated unslotted weapons survive a second backpack save with separate item IDs',async()=>{
    const p=profile(), theater=profile();
    const entry={path:'/Game/Weapons/WeaponItemData/Assault/Assault_Auto_T02.Assault_Auto_T02',count:1,slot:-1};
    for(let i=0;i<2;i++) {
        assert.equal((await route('POST','zone/leave',p,{accountId,backpack:[entry,entry],materialCounts:[]},theater)).code,200);
        assert.equal(Object.keys(theater.items).length,2);
    }
});
test('outpost upgrade cannot jump over a level',async()=>{
    const p=profile({},{limbo_outposts:{1:{Outpost_HarvestingOptimizer:1}}});
    assert.equal((await route('POST','outpost/upgrade',p,{accountId,outpost:1,structure:'Outpost_HarvestingOptimizer',level:3,accountItems:[]})).code,409);
    assert.equal(p.stats.attributes.limbo_outposts[1].Outpost_HarvestingOptimizer,1);
});

test('v4 restores starter stock once, grants original starter recipes, removes legacy BluGlo',async()=>{
    const p=profile({old:item('AccountResource.blugloitemdata',100),wood:item('Resource.wooditemdata',17)}, {limbo_starter_stock_v4:false});
    const t=profile();const r=await route('GET','loadout/:accountId',p,{},t);
    assert.match(r.body,/stock_schema 5/);assert.doesNotMatch(r.body,/BluGloWorldItemData/);
    assert.equal(new Wrapper(p).getQuantity('AccountResource.blugloitemdata'),0);
    const starter=require('../src/util/starter');
    for(const [id,count] of Object.entries(starter.kStarterStock)) assert.equal(new Wrapper(p).getQuantity(id),id==='Resource.wooditemdata'?17:count);
    for(const id of starter.kStarterSchematics){assert.ok(getItem(id),id);assert.equal(new Wrapper(p).getQuantity(id),1,id);}
    const wood='/Game/Loot/ResourcePickups/WoodItemData.WoodItemData';
    const med='/Game/Weapons/AmmoItemData/AmmoDataBulletsMedium.AmmoDataBulletsMedium';
    assert.equal((await route('POST','zone/leave',p,{accountId,backpack:[],materialCounts:[{path:wood,count:0},{path:med,count:0}]},t)).code,200);
    await route('GET','loadout/:accountId',p,{},t);assert.equal(new Wrapper(p).getQuantity('Resource.wooditemdata'),0);assert.equal(new Wrapper(p).getQuantity('Ammo.ammodatabulletsmedium'),0);
});
test('BluGlo cannot persist via old delta, stock snapshot or backpack',async()=>{
    const p=profile(),t=profile();const path='/Game/Missions/Secondary/BluGlo/BluGloWorldItemData.BluGloWorldItemData';
    assert.equal((await route('POST','zone/leave',p,{accountId,materials:[{path,delta:8}],backpack:[{path,count:8,slot:-1}]},t)).code,200);
    assert.equal(Object.keys(t.items).length,0);assert.equal(new Wrapper(p).getQuantity('AccountResource.blugloitemdata'),0);
    assert.equal((await route('POST','zone/leave',p,{accountId,backpack:[],materialCounts:[{path,count:8}]},t)).code,200);
    assert.doesNotMatch((await route('GET','loadout/:accountId',p,{},t)).body,/BluGloWorldItemData/);
});
test('a broken backpack no longer prevents saving materials or reload ammo',async()=>{
    const p=profile({wood:item('Resource.wooditemdata',100)}),t=profile({bad:item('WorldItem.unavailable',1,{asset_path:'/Game/Unavailable.Unavailable'})});
    const r=await route('POST','zone/leave',p,{accountId,backpack:[],preserveBackpack:true,materialCounts:[{path:'/Game/Loot/ResourcePickups/WoodItemData.WoodItemData',count:25},{path:'/Game/Weapons/AmmoItemData/AmmoDataBulletsMedium.AmmoDataBulletsMedium',count:60}]},t);
    assert.equal(r.code,200);assert.equal(new Wrapper(p).getQuantity('Resource.wooditemdata'),25);assert.equal(new Wrapper(p).getQuantity('Ammo.ammodatabulletsmedium'),60);assert.ok(t.items.bad);
});

test('Upgrade Pack has its own provisional low top-grade odds',()=>{
    let x=12345;const rnd=()=>((x=(Math.imul(x,1664525)+1013904223)>>>0)/2**32);let high=0;
    for(let i=0;i<10000;i++){const r=rollSchematic(rnd,'CardPack.cardpack_bronze').Properties.Rarity||'';if(/Legendary|Badass|Epic/.test(r))high++;}
    assert.ok(high>30&&high<180,`top grade count ${high}`);
});

test('outpost reconciliation distinguishes a finished onboarding defense from an unplayed account',async()=>{
    const o=require('../src/util/outposts');const p=profile();assert.equal(o.seed(p),false);assert.equal(o.completedLevel(p,1),0);
    p.items.next=item('Quest.homebaseonboardingafteroutpost',1,{quest_state:'Active'});assert.equal(o.syncCompletedOutposts(p),true);assert.equal(o.completedLevel(p,1),1);
    const l=await route('GET','loadout/:accountId',p);assert.match(l.body,/defended 1 1/);assert.match(l.body,/structure 1 Outpost_StormShield 1/);assert.match(l.body,/defended 2 0/);
});
test('real Stonewood victory advances first defense; ordinary mission cannot impersonate outpost',async()=>{
    const t=require('../common/world_info.json').missions[0];const m=t.availableMissions.find(m=>m.missionGuid==='6A5026B5E31B45D5A2E3E00F65000001');assert.ok(m);
    const q='Quest.outpostquest_t1_l1';const p=profile({quest:item(q,1,generateAttributes(q))});
    const args={accountId,theaterId:t.theaterId,missionGuid:m.missionGuid,outpost:1,victory:true};
    const normal=t.availableMissions.find(x=>/MissionGen_1Gate/.test(x.missionGenerator));assert.equal((await route('POST','mission/end',p,{...args,missionGuid:normal.missionGuid})).code,400);
    assert.equal((await route('POST','mission/end',p,args)).code,200);assert.equal(require('../src/util/outposts').completedLevel(p,1),1);
    assert.equal(p.stats.attributes.limbo_outposts[1].Outpost_StormShield,1);
});
test('amplifier recipe is gated on first defense; crafted ingredient persists as stock with exact original costs',async()=>{
    const recipe='Schematic.outpostupgrade_stormshieldamplifier',amp='Ingredient.outpostupgrade_stormshieldamplifier';const path='/Game/Loot/Ingredients/OutpostUpgrade_StormShieldAmplifier.OutpostUpgrade_StormShieldAmplifier';
    const p=profile(),t=profile();await route('GET','loadout/:accountId',p,{},t);assert.equal(new Wrapper(p).getQuantity(recipe),0);
    p.items.q=item('Quest.outpostquest_t1_l1',1,{quest_state:'Completed'});await route('GET','loadout/:accountId',p,{},t);assert.equal(new Wrapper(p).getQuantity(recipe),1);
    assert.deepEqual(getItem(recipe).Properties.Requirements.map(x=>x.Count),[300,300,300]);
    assert.equal((await route('POST','zone/leave',p,{accountId,backpack:[],materialCounts:[{path,count:1}]},t)).code,200);
    assert.equal(new Wrapper(p).getQuantity(amp),1);assert.ok((await route('GET','loadout/:accountId',p,{},t)).body.includes(`item ${path} 1`));
    assert.equal((await route('POST','zone/leave',p,{accountId,backpack:[],materialCounts:[{path,count:0}]},t)).code,200);assert.equal(new Wrapper(p).getQuantity(amp),0);
});
test('daily bonus is stable on the same UTC day, varied across dates, resolves real definitions',()=>{
    const daily=require('../src/util/dailyMissionRewards'); const t=require('../common/world_info.json').missions[0];const m=t.availableMissions.find(x=>/MissionGen_1Gate/.test(x.missionGenerator));
    assert.deepEqual(daily.dailyBonus(t.theaterId,m.missionGuid,new Date('2026-12-03T00:01:00Z')),daily.dailyBonus(t.theaterId,m.missionGuid,new Date('2026-12-03T23:59:00Z')));
    const kinds=new Set(),distinct=new Set();for(let i=0;i<120;i++){const r=daily.dailyBonus(t.theaterId,m.missionGuid,new Date(Date.UTC(2026,0,i+1)));const id=ot65.profileItemOf(r.itemType);assert.ok(getItem(id),r.itemType);kinds.add(id.split('.')[0]);distinct.add(id);}
    assert.ok(kinds.has('Worker'));assert.ok(kinds.has('Schematic'));assert.ok(kinds.has('AccountResource'));assert.ok(distinct.size>10);
    const now=daily.displayedRewards(m,t.theaterId);assert.equal(now.items.length,(m.missionRewards?.items||[]).length+1);
});
test('region access requires completed predecessor defense chains',async()=>{
    const a=require('../src/util/regionAccess'); const p=profile();const world=require('../common/world_info.json');
    assert.equal(a.maxRegion(p),1);assert.equal((await route('POST','lobby/play',p,{accountId,theaterId:world.theaters[3].uniqueId})).code,403);
    p.items.t1=item('Quest.outpostquest_t1_l6',1,{quest_state:'Claimed'});assert.equal(a.maxRegion(p),2);assert.equal((await route('GET','region-access/:accountId',p)).body.maxRegion,2);
    p.items.t2=item('Quest.outpostquest_t2_l6',1,{quest_state:'Claimed'});assert.equal(a.maxRegion(p),3);
});
test('permanent death is enabled by default, preserves schematics, and permits recruitment after last hero',async()=>{
    const prev=process.env.OT65_PERMADEATH;try{
        process.env.OT65_PERMADEATH='0';const p=profile({h:item('Hero.class_commando',1,{hero_name:'Fallen Tester'}),s:item('Schematic.ammo_bulletsmedium'),w:item('Resource.wooditemdata',50)},{defaultHeroId:'h'}),t=profile({w:item('Weapon.assault_auto_t02')});
        const body={accountId,deathHeroId:'h',backpack:[],materialCounts:[{path:'/Game/Loot/ResourcePickups/WoodItemData.WoodItemData',count:0}]};
        assert.equal((await route('POST','zone/leave',p,body,t)).code,400);assert.ok(p.items.h);
        delete process.env.OT65_PERMADEATH;assert.match((await route('GET','loadout/:accountId',p,{},t)).body,/permadeath_hero h/);
        assert.equal((await route('POST','zone/leave',p,{...body,deathHeroId:'s'},t)).code,400);assert.ok(p.items.s);
        assert.equal((await route('POST','zone/leave',p,body,t)).code,200);assert.equal(p.items.h,undefined);assert.ok(p.items.s);assert.equal(new Wrapper(p).getQuantity('Resource.wooditemdata'),0);assert.equal(p.stats.attributes.defaultHeroId,'');assert.deepEqual(t.items,{});
        assert.deepEqual(p.stats.attributes.ot65_fallen_hero,{id:'h',name:'Fallen Tester'});
        assert.equal((await route('POST','zone/leave',p,body,t)).body.alreadyRemoved,true);
        assert.deepEqual(p.stats.attributes.ot65_fallen_hero,{id:'h',name:'Fallen Tester'});
        const w=require('../common/world_info.json');assert.equal((await route('POST','lobby/play',p,{accountId,theaterId:w.theaters[0].uniqueId})).code,403);
        assert.equal((await mcp('CreateHero',p,{heroName:'Replacement',gender:1,heroTemplateId:'Hero.class_commando'})).res.code,200);assert.ok(p.items[p.stats.attributes.defaultHeroId]);
        assert.equal((await mcp('SetDefaultHero',p,{defaultHeroId:'s'})).res.code,400);
    }finally{if(prev===undefined)delete process.env.OT65_PERMADEATH;else process.env.OT65_PERMADEATH=prev;}
});

test('specific original schematic packs retain tier and quality; specialized packs retain item class',()=>{
    const {packRewards,schematics}=require('../src/util/packLoot');
    const byId=new Map(schematics.map(s=>[s.item.templateId,s]));
    const rare=packRewards('CardPack.cardpack_schematic_t02_rare',()=>0.5);
    assert.equal(rare.length,1);assert.equal(byId.get(rare[0].templateId).tier,2);assert.equal(byId.get(rare[0].templateId).quality,'Rare');
    for(const [suffix,kind] of [['traps','FortTrapItemDefinition'],['melee','FortWeaponMeleeItemDefinition'],['ranged','FortWeaponRangedItemDefinition']]){
        const loot=packRewards('CardPack.cardpack_bronze_'+suffix,()=>0.5);assert.equal(loot.length,6);
        assert.ok(loot.every(x=>suffix==='traps'?byId.get(x.templateId).def.prefix==='Trap':byId.get(x.templateId).def.Type===kind));
    }
});
test('personnel packs grant survivors/managers, not weapons; unsupported packs are retained',async()=>{
    const {packRewards}=require('../src/util/packLoot');
    const worker=packRewards('CardPack.cardpack_worker_t01',()=>0.5);assert.equal(worker.length,1);assert.equal(worker[0].templateId,'Worker.workerbasic_t01');
    const manager=packRewards('CardPack.cardpack_manager_t01',()=>0.5);assert.equal(manager.length,1);assert.ok(getItem(manager[0].templateId).Properties.bIsManager);
    const rare=packRewards('CardPack.cardpack_rare_personnel',()=>0.5);assert.equal(rare.length,10);assert.ok(rare.every(x=>x.templateId.startsWith('Worker.')));
    const p=profile({pack:item('CardPack.zonecardpack_world_crystal_t02')});await assert.rejects(mcp('OpenCardPack',p,{cardPackItemId:'pack'}),/not been consumed/);assert.equal(p.items.pack.quantity,1);
});
test('explicit original V-bucks boost pack grants named amount',async()=>{
    const p=profile({pack:item('CardPack.zonecardpack_resources_mtx_boost50'),cash:item('Currency.mtxcomplimentary',10)});
    await mcp('OpenCardPack',p,{cardPackItemId:'pack'});assert.equal(new Wrapper(p).getQuantity('Currency.mtxcomplimentary'),60);assert.equal(p.items.pack,undefined);
});
test('weapon wear round trips through backend; malformed wear rejected',async()=>{
    const {originalDurability}=require('../src/util/gameData');const id='Weapon.assault_auto_t02';assert.equal(originalDurability(id),125);assert.equal(generateAttributes(id).durability,125);
    const p=profile(),t=profile();const entry={path:'/Game/Weapons/WeaponItemData/Assault/Assault_Auto_T02.Assault_Auto_T02',count:1,slot:2,durability:73.25};
    assert.equal((await route('POST','zone/leave',p,{accountId,backpack:[entry],materialCounts:[]},t)).code,200);
    assert.equal(Object.values(t.items)[0].attributes.durability,73.25);
    assert.match((await route('GET','loadout/:accountId',p,{},t)).body,/Assault_Auto_T02\.Assault_Auto_T02 1 2 73.25/);
    assert.equal((await route('POST','zone/leave',p,{accountId,backpack:[{...entry,durability:-2}],materialCounts:[]},t)).code,400);
    assert.equal(Object.values(t.items)[0].attributes.durability,73.25);
});
test('known original victory badges match generator; no award on failure or unknown generator',async()=>{
    const {victoryBadge}=require('../src/util/missionBadges');assert.equal(victoryBadge({missionGenerator:'MissionGen_1Gate_C'}),'Badge.gate_closedgate');assert.equal(victoryBadge({missionGenerator:'MissionGen_DeliverTheGoods_C'}),'Badge.deliverthegoods_victory');assert.equal(victoryBadge({missionGenerator:'MissionGen_Unknown_C'}),null);
    const w=require('../common/world_info.json');const t=w.missions[0];const m=t.availableMissions.find(x=>victoryBadge(x));assert.ok(m);const p=profile();const base={accountId,theaterId:t.theaterId,missionGuid:m.missionGuid};
    await route('POST','mission/end',p,{...base,victory:false});assert.equal(new Wrapper(p).getQuantity(victoryBadge(m)),0);
    const r=await route('POST','mission/end',p,{...base,victory:true});assert.equal(r.code,200);assert.equal(new Wrapper(p).getQuantity(victoryBadge(m)),1);assert.ok(r.body.badges.some(x=>x.templateId===victoryBadge(m)));
});

test('outpost map status uses earned defenses rather than unearned raw upgrades and is region-specific',async()=>{
    const p=profile({q:item('Quest.outpostquest_t1_l1',1,{quest_state:'Claimed'})},{limbo_outposts:{1:{Outpost_StormShield:2,Outpost_HarvestingOptimizer:1},2:{Outpost_StormShield:1}}});
    const r=await route('GET','region-access/:accountId',p);
    assert.equal(r.body.outpost1Text,'1 1 0 0 0 0');assert.equal(r.body.outpost2Text,'0 0 0 0 0 0');assert.equal(r.body.maxRegion,1);
    assert.equal((await route('GET','region-access/:accountId',profile())).body.outpost1Text,'0 0 0 0 0 0');
});
test('confirmed first outpost defense persists without advancing an unplayed or inactive quest',async()=>{
    const t=require('../common/world_info.json').missions[0];const m=t.availableMissions.find(x=>x.missionGuid==='6A5026B5E31B45D5A2E3E00F65000001');
    const args={accountId,theaterId:t.theaterId,missionGuid:m.missionGuid,outpost:1,level:1};
    const q='Quest.outpostquest_t1_l1',q2='Quest.outpostquest_t1_l2';
    const p=profile({q:item(q,1,generateAttributes(q)),q2:item(q2,1,generateAttributes(q2))});
    assert.equal((await route('POST','outpost/defense',profile(),args)).code,409);
    assert.equal((await route('POST','outpost/defense',p,{...args,level:3})).code,409);
    assert.equal((await route('POST','outpost/defense',p,{...args,outpost:2})).code,400);
    assert.equal((await route('POST','outpost/defense',p,{...args,missionGuid:t.availableMissions.find(x=>/MissionGen_1Gate/.test(x.missionGenerator)).missionGuid})).code,400);
    assert.equal((await route('POST','outpost/defense',p,args)).body.defendedText,'1');
    const saves=p.saved;assert.equal((await route('POST','outpost/defense',p,args)).body.defendedText,'1');assert.equal(p.saved,saves);
    assert.equal(p.stats.attributes.limbo_outposts[1].Outpost_StormShield,1);
    assert.equal((await route('GET','region-access/:accountId',p)).body.outpost1Text,'1 0 0 0 0 0');
    assert.match((await route('GET','loadout/:accountId',p)).body,/defended 1 1/);
    assert.equal(p.items.q2.attributes.quest_state,'Active');
    const report={...args,victory:true,defenseLevel:1};
    assert.equal((await route('POST','mission/end',p,report)).code,200);assert.equal(p.items.q2.attributes.quest_state,'Active');
    assert.equal((await route('POST','mission/end',p,{...report,defenseLevel:7})).code,400);
});
test('exact native mission victory can complete the first defense without an actor observation',async()=>{
    const t=require('../common/world_info.json').missions[0];const q='Quest.outpostquest_t1_l1';const p=profile({q:item(q,1,generateAttributes(q))});
    const args={accountId,theaterId:t.theaterId,missionGuid:'6A5026B5E31B45D5A2E3E00F65000001',outpost:1,victory:true,defenseLevel:1};
    assert.equal((await route('POST','mission/end',p,{...args,victory:false})).code,200);assert.equal(require('../src/util/outposts').completedLevel(p,1),0);
    assert.equal((await route('POST','mission/end',p,args)).code,200);assert.equal(require('../src/util/outposts').completedLevel(p,1),1);
});

test('Stonewood harvesting installation completes the exact quest and retains reward claim',async()=>{
    const q='Quest.outpostquest_harvesting';const p=profile({quest:item(q,1,generateAttributes(q))});
    const args={accountId,outpost:1,structure:'Outpost_HarvestingOptimizer',level:1,accountItems:[]};
    assert.equal((await route('POST','outpost/upgrade',p,{...args,level:2})).code,409);
    assert.equal(p.items.quest.attributes.quest_state,'Active');
    assert.equal((await route('POST','outpost/upgrade',p,{...args,outpost:2})).code,200);
    assert.equal(p.items.quest.attributes.quest_state,'Active');
    assert.equal((await route('POST','outpost/upgrade',p,args)).code,200);
    assert.equal(p.items.quest.attributes.completion_complete_outpost_harvesting,1);
    assert.equal(p.items.quest.attributes.quest_state,'Completed');
    assert.equal(require('../src/util/outposts').syncStructureQuests(p),false);
    assert.equal(new Wrapper(p).getQuantity('CardPack.cardpack_worker_t01'),0);
});
test('existing optimizer restores missed objective on QuestLogin, with an actual quest change',async()=>{
    const q='Quest.outpostquest_harvesting';const p=profile({quest:item(q,1,generateAttributes(q))},{limbo_outposts:{1:{Outpost_HarvestingOptimizer:2}}});
    const {req}=await mcp('QuestLogin',p,{});
    assert.equal(p.items.quest.attributes.quest_state,'Completed');
    assert.ok(req.mcp.profileChanges.some(c=>c.attributeName==='completion_complete_outpost_harvesting' && c.attributeValue===1));
    const saved=p.saved;await mcp('QuestLogin',p,{});assert.equal(p.saved,saved);
});
test('amplifier installation consumes the last ingredient snapshot and persists separately from defense victory',async()=>{
    const t=require('../common/world_info.json').missions[0];const m=t.availableMissions.find(x=>/MissionGen_TheOutpost_PvE_01\b/.test(x.missionGenerator));
    const q='Quest.outpostquest_t1_l2',amp='Ingredient.outpostupgrade_stormshieldamplifier',path='/Game/Loot/Ingredients/OutpostUpgrade_StormShieldAmplifier.OutpostUpgrade_StormShieldAmplifier';
    const p=profile({first:item('Quest.outpostquest_t1_l1',1,{quest_state:'Claimed'}),quest:item(q,1,generateAttributes(q)),amp:item(amp)});
    const theater=profile();const args={accountId,backpack:[],materialCounts:[{path,count:0}],amplifierInstall:{outpost:1,level:2,theaterId:t.theaterId,missionGuid:m.missionGuid}};
    const before=await route('GET','loadout/:accountId',p,{},theater);assert.match(before.body,/active_defense 1 2/);assert.match(before.body,/installed 1 0/);
    assert.equal((await route('POST','zone/leave',p,{...args,materialCounts:[]},theater)).code,400);
    assert.equal((await route('POST','zone/leave',p,{...args,amplifierInstall:{...args.amplifierInstall,level:3}},theater)).code,409);
    assert.equal((await route('POST','zone/leave',p,{...args,amplifierInstall:{...args.amplifierInstall,outpost:2}},theater)).code,400);
    assert.equal(new Wrapper(p).getQuantity(amp),1);
    assert.equal((await route('POST','zone/leave',p,args,theater)).code,200);
    assert.equal(new Wrapper(p).getQuantity(amp),0);
    assert.equal(p.stats.attributes.limbo_outpost_installed[1],2);
    assert.equal(p.items.quest.attributes.quest_state,'Active');
    assert.equal(require('../src/util/outposts').completedLevel(p,1),1);
    assert.equal((await route('POST','zone/leave',p,args,theater)).code,200);
    const after=await route('GET','loadout/:accountId',p,{},theater);assert.match(after.body,/installed 1 2/);assert.match(after.body,/defended 1 1/);
    assert.equal((await route('POST','outpost/defense',p,{...args.amplifierInstall,accountId})).code,200);
    assert.equal(require('../src/util/outposts').completedLevel(p,1),2);
});

test('gadget slots preserve empty first slot and account clears override stale hero',async()=>{
 const p=profile({h:item('Hero.class_commando',1,{mode_loadouts:[{loadoutName:'PvE',selectedGadgets:['G_AirStrike']}]})},{defaultHeroId:'h',mode_loadouts:[{loadoutName:'PvE',selectedGadgets:[null,{gadgetPersistentName:'G_AdrenalineRush'}]}]});
 let r=await route('GET','loadout/:accountId',p);assert.match(r.body,/gadget_slot 1 G_AdrenalineRush/);assert.doesNotMatch(r.body,/gadget_slot 0 /);
 p.stats.attributes.mode_loadouts[0].selectedGadgets=[];r=await route('GET','loadout/:accountId',p);assert.doesNotMatch(r.body,/gadget_slot /);
});

test('account gadget selection saves original OT6 mode stat notification fields',async()=>{
 const p=profile();const {req,res}=await mcp('SetModeLoadout',p,{modeLoadout:{loadoutName:'PvE',selectedGadgets:[null,'G_AdrenalineRush']}});
 assert.equal(res.code,200);assert.equal(req.mcp.profileChanges[0].name,'mode_loadouts');assert.deepEqual(req.mcp.profileChanges[0].value,p.stats.attributes.mode_loadouts);
 const r=await route('GET','loadout/:accountId',p);assert.match(r.body,/gadget_slot 1 G_AdrenalineRush/);
});

test('Outpost storage deposit and withdrawal preserve stock, region isolation and saved equipment metadata',async()=>{
    const t=require('../common/world_info.json').missions[0];
    const m=t.availableMissions.find(x=>/MissionGen_TheOutpost_PvE_01\b/.test(x.missionGenerator));
    const ammo='/Game/Weapons/AmmoItemData/AmmoDataBulletsMedium.AmmoDataBulletsMedium';
    const gun='/Game/Weapons/WeaponItemData/Foo.Foo';
    const p=profile({ammo:item('Ammo.ammodatabulletsmedium',100)},{limbo_outposts:{1:{Outpost_StorageVault:1}}});
    const other=[{path:gun,count:1,durability:25,level:2,loadedAmmo:12}];
    const theater=profile({},{limbo_outpost_storage:{2:other}});
    const meta={outpost:1,theaterId:t.theaterId,missionGuid:m.missionGuid};
    const entries=[{path:ammo,count:40,durability:-1,level:1,loadedAmmo:0},{path:gun,count:1,durability:18,level:3,loadedAmmo:6}];
    const args={accountId,backpack:[],materialCounts:[{path:ammo,count:60}],storageVault:{...meta,items:entries}};
    for(let i=0;i<2;i++) assert.equal((await route('POST','zone/leave',p,args,theater)).code,200);
    assert.equal(new Wrapper(p).getQuantity('Ammo.ammodatabulletsmedium'),60);
    assert.deepEqual(theater.stats.attributes.limbo_outpost_storage[1],entries);
    assert.deepEqual(theater.stats.attributes.limbo_outpost_storage[2],other);
    let load=await route('GET','loadout/:accountId',p,{},theater);
    assert.match(load.body,/storage_schema 1/);
    assert.ok(load.body.includes(`storage 1 ${ammo} 40 -1 1 0`));
    assert.ok(load.body.includes(`storage 1 ${gun} 1 18 3 6`));
    assert.ok(load.body.includes(`storage 2 ${gun} 1 25 2 12`));
    // Ordinary mission leave must not overwrite any vault.
    assert.equal((await route('POST','zone/leave',p,{accountId,backpack:[],materialCounts:[{path:ammo,count:55}]},theater)).code,200);
    assert.deepEqual(theater.stats.attributes.limbo_outpost_storage[1],entries);
    // Partial withdrawal, then last item withdrawal.
    assert.equal((await route('POST','zone/leave',p,{...args,materialCounts:[{path:ammo,count:75}],storageVault:{...meta,items:[{...entries[0],count:20},entries[1]]}},theater)).code,200);
    assert.equal(new Wrapper(p).getQuantity('Ammo.ammodatabulletsmedium'),75);
    assert.equal((await route('POST','zone/leave',p,{...args,backpack:[{path:gun,count:1,durability:18,slot:-1}],materialCounts:[{path:ammo,count:95}],storageVault:{...meta,items:[]}},theater)).code,200);
    assert.equal(new Wrapper(p).getQuantity('Ammo.ammodatabulletsmedium'),95);
    assert.deepEqual(theater.stats.attributes.limbo_outpost_storage[1],[]);
    assert.deepEqual(theater.stats.attributes.limbo_outpost_storage[2],other);
    assert.equal(Object.values(theater.items)[0].attributes.durability,18);
});
test('storage rejects invalid region, unbuilt vault, temporary items and invalid quantities before inventory changes',async()=>{
    const t=require('../common/world_info.json').missions[0];
    const m=t.availableMissions.find(x=>/MissionGen_TheOutpost_PvE_01\b/.test(x.missionGenerator));
    const path='/Game/Weapons/AmmoItemData/AmmoDataBulletsMedium.AmmoDataBulletsMedium';
    const p=profile({ammo:item('Ammo.ammodatabulletsmedium',100)});const theater=profile();
    const meta={outpost:1,theaterId:t.theaterId,missionGuid:m.missionGuid};
    const args={accountId,backpack:[],materialCounts:[{path,count:60}],storageVault:{...meta,items:[{path,count:40}]}};
    assert.equal((await route('POST','zone/leave',p,args,theater)).code,409);
    p.stats.attributes.limbo_outposts={1:{Outpost_StorageVault:1}};
    for(const vault of [{...args.storageVault,outpost:2},{...args.storageVault,items:[{path,count:-1}]},{...args.storageVault,items:[{path:'/Game/Missions/Secondary/BluGlo/BlugloWorldItemData.BluGloWorldItemData',count:1}]},{...args.storageVault,items:[{path,count:40,loadedAmmo:-2}]}])
        assert.equal((await route('POST','zone/leave',p,{...args,storageVault:vault},theater)).code,400);
    assert.equal(new Wrapper(p).getQuantity('Ammo.ammodatabulletsmedium'),100);
    assert.equal(theater.stats.attributes.limbo_outpost_storage,undefined);
    assert.equal(p.saved,undefined);assert.equal(theater.saved,undefined);
});

test('hero-only gadget edit replaces stale account selection and handles capitalized OT fields',async()=>{
 const p=profile({h:item('Hero.class_commando')},{defaultHeroId:'h',mode_loadouts:[{loadoutName:'PvE',selectedGadgets:['G_AirStrike']}]});
 const {res}=await mcp('SetModeLoadout',p,{HeroId:'h',HeroModeLoadout:{LoadoutName:'PVE',SelectedGadgets:[null,{GadgetPersistentName:'G_AdrenalineRush'}]}});
 assert.equal(res.code,200);const r=await route('GET','loadout/:accountId',p);assert.match(r.body,/gadget_slot 1 G_AdrenalineRush/);assert.doesNotMatch(r.body,/gadget_slot 0 /);
});
test('valid account gadget update survives an empty optional hero loadout',async()=>{
 const p=profile();const {res}=await mcp('SetModeLoadout',p,{heroModeLoadout:{},modeLoadout:{loadoutName:'PvE',selectedGadgets:['G_AdrenalineRush']}});assert.equal(res.code,200);
 const r=await route('GET','loadout/:accountId',p);assert.match(r.body,/gadget_slot 0 G_AdrenalineRush/);
});

test('outpost player builds save, load, clear and remain isolated by region',async()=>{
    const t=require('../common/world_info.json').missions[0];
    const m=t.availableMissions.find(x=>/MissionGen_TheOutpost_PvE_01\b/.test(x.missionGenerator));
    const p=profile(), other=[{path:'/Game/Building/ActorBlueprints/Player/Wood/L1/PBWA_W1_Solid.PBWA_W1_Solid_C',position:[1,2,3],rotation:[0,90,0],mirrored:false}];
    const theater=profile({},{limbo_outpost_builds:{2:other}});
    const pieces=[{...other[0],position:[-512,1024,256],mirrored:true}];
    const base={accountId,backpack:[],materialCounts:[]};
    const meta={outpost:1,theaterId:t.theaterId,missionGuid:m.missionGuid};
    for(let i=0;i<2;i++) assert.equal((await route('POST','zone/leave',p,{...base,outpostBuilds:{...meta,pieces}},theater)).code,200);
    assert.deepEqual(theater.stats.attributes.limbo_outpost_builds[1],pieces);
    assert.deepEqual(theater.stats.attributes.limbo_outpost_builds[2],other);
    const load=await route('GET','loadout/:accountId',p,{},theater);
    assert.match(load.body,/build_schema 1/);
    assert.ok(load.body.includes(`build 1 ${pieces[0].path} -512 1024 256 0 90 0 1`));
    assert.equal((await route('POST','zone/leave',p,base,theater)).code,200);
    assert.deepEqual(theater.stats.attributes.limbo_outpost_builds[1],pieces);
    assert.equal((await route('POST','zone/leave',p,{...base,outpostBuilds:{...meta,pieces:[]}},theater)).code,200);
    assert.deepEqual(theater.stats.attributes.limbo_outpost_builds[1],[]);
    assert.deepEqual(theater.stats.attributes.limbo_outpost_builds[2],other);
});
test('invalid outpost build reports cannot overwrite saved layout or debit stock',async()=>{
    const t=require('../common/world_info.json').missions[0];
    const m=t.availableMissions.find(x=>/MissionGen_TheOutpost_PvE_01\b/.test(x.missionGenerator));
    const good={path:'/Game/Building/ActorBlueprints/Player/Wood/L1/PBWA_W1_Solid.PBWA_W1_Solid_C',position:[0,0,0],rotation:[0,0,0],mirrored:false};
    const p=profile({wood:item('Resource.wooditemdata',100)}),theater=profile({},{limbo_outpost_builds:{1:[good]}});
    const meta={outpost:1,theaterId:t.theaterId,missionGuid:m.missionGuid,pieces:[good]};
    const base={accountId,backpack:[],materialCounts:[{path:'/Game/Loot/ResourcePickups/WoodItemData.WoodItemData',count:0}]};
    for(const bad of [{...meta,outpost:2},{...meta,pieces:[{...good,path:'/Game/Other/Actor.Actor_C'}]},{...meta,pieces:[{...good,position:[1,2,Infinity]}]},{...meta,pieces:[{...good,mirrored:1}]}])
        assert.equal((await route('POST','zone/leave',p,{...base,outpostBuilds:bad},theater)).code,400);
    assert.deepEqual(theater.stats.attributes.limbo_outpost_builds[1],[good]);
    assert.equal(new Wrapper(p).getQuantity('Resource.wooditemdata'),100);
});

test('Expand the Outpost grants its original class plan once after confirmed second defense',async()=>{
    const t=require('../common/world_info.json').missions[0];
    const m=t.availableMissions.find(x=>/MissionGen_TheOutpost_PvE_01\b/.test(x.missionGenerator));
    const q='Quest.outpostquest_t1_l2', p=profile({first:item('Quest.outpostquest_t1_l1',1,{quest_state:'Claimed'}),quest:item(q,1,generateAttributes(q))},{limbo_outpost_installed:{1:2}});
    const args={accountId,theaterId:t.theaterId,missionGuid:m.missionGuid,outpost:1,level:2};
    assert.equal(p.items.quest.attributes.quest_state,'Active');
    assert.equal((await route('POST','mission/end',p,{...args,victory:false,defenseLevel:2})).code,200);
    assert.equal(p.items.quest.attributes.quest_state,'Active');
    assert.equal((await route('POST','outpost/defense',p,args)).code,200);
    assert.equal(p.items.quest.attributes.completion_complete_outpost_1_2,1);
    assert.equal(p.items.quest.attributes.quest_state,'Completed');
    assert.equal((await mcp('ClaimQuestReward',p,{questId:'quest'})).res.code,200);
    assert.equal(new Wrapper(p).getQuantity('AccountResource.constructionplans_class'),1);
    assert.equal((await mcp('ClaimQuestReward',p,{questId:'quest'})).res.code,400);
    assert.equal(new Wrapper(p).getQuantity('AccountResource.constructionplans_class'),1);
});


test('SetHeroModeLoadout direct selection persists for hero and account',async()=>{
 const p=profile({h:item('Hero.class_commando')},{defaultHeroId:'h'});
 const {res}=await mcp('SetHeroModeLoadout',p,{HeroId:'h',LoadoutName:'PvE',SelectedGadgets:[null,{GadgetPersistentName:'G_AdrenalineRush'}]});
 assert.equal(res.code,200);assert.deepEqual(p.items.h.attributes.mode_loadouts[0].selectedGadgets,[null,{GadgetPersistentName:'G_AdrenalineRush'}]);
 const r=await route('GET','loadout/:accountId',p);assert.match(r.body,/gadget_slot 1 G_AdrenalineRush/);assert.doesNotMatch(r.body,/gadget_slot 0 /);
});
test('old capitalized gadget properties cannot shadow new selections after merging',async()=>{
 const p=profile({},{mode_loadouts:[{LoadoutName:'PvE',SelectedGadgets:['G_AirStrike']}]});
 const {res}=await mcp('SetModeLoadout',p,{modeLoadout:{loadoutName:'PvE',selectedGadgets:['G_AdrenalineRush']}});assert.equal(res.code,200);
 assert.equal(Object.keys(p.stats.attributes.mode_loadouts[0]).filter(k=>k.toLowerCase()==='selectedgadgets').length,1);
 const r=await route('GET','loadout/:accountId',p);assert.match(r.body,/gadget_slot 0 G_AdrenalineRush/);assert.doesNotMatch(r.body,/gadget_slot 0 G_AirStrike/);
});
test('nested persistent gadget identifier and kit names survive native handoff',async()=>{
 const p=profile({},{mode_loadouts:[{loadoutName:'PvE',selectedGadgets:[{GadgetPersistentName:{PlainNameString:'G_AdrenalineRush'},gadget:{other:true}},'Kit_Generic_Banner']}]});
 const r=await route('GET','loadout/:accountId',p);assert.match(r.body,/gadget_slot 0 G_AdrenalineRush/);assert.match(r.body,/gadget_slot 1 Kit_Generic_Banner/);
});

test('critical amplifier and cart track schematics and items cannot be recycled',async()=>{
    const templates=['Schematic.outpostupgrade_stormshieldamplifier','Ingredient.outpostupgrade_stormshieldamplifier','Schematic.trap_floor_track','Trap.trap_floor_track','Gadget.g_track'];
    for (const templateId of templates) {
        const p=profile({mission:item(templateId,2)});
        const {res,req}=await mcp('RecycleItem',p,{targetItemId:'mission',quantity:1});
        assert.equal(res.code,403);assert.equal(res.body.error,'protected_mission_item');
        assert.equal(p.items.mission.quantity,2);assert.equal(req.mcp.profileChanges.length,0);assert.equal(p.saved,undefined);
    }
});
test('launcher permadeath status is read-only and reflects backend environment',async()=>{
    const previous=process.env.OT65_PERMADEATH;
    try {const p=profile();for(const enabled of [false,true,false]) {process.env.OT65_PERMADEATH=enabled?'1':'0';const result=await route('GET','permadeath',p);assert.equal(result.code,200);assert.deepEqual(result.body,{enabled});assert.equal(p.saved,undefined);}}
    finally {if(previous===undefined)delete process.env.OT65_PERMADEATH;else process.env.OT65_PERMADEATH=previous;}
});

test('Update 51 Survivor Llama purchase and opening yields five personnel',async()=>{
    const offer=require('../common/catalog.json').storefronts.flatMap(s=>s.catalogEntries).find(o=>o.itemGrants?.some(g=>g.templateId==='CardPack.cardpack_bronze_personnel'));
    assert.ok(offer);assert.equal(offer.title,'Survivor Llama');const price=offer.prices[0];
    const p=profile({cash:item('Currency.mtxcomplimentary',200)});
    assert.equal((await mcp('PurchaseCatalogEntry',p,{offerId:offer.offerId,purchaseQuantity:1,currency:price.currencyType,currencySubType:price.currencySubType,expectedTotalPrice:price.finalPrice})).res.code,200);
    const id=Object.keys(p.items).find(k=>p.items[k].templateId==='CardPack.cardpack_bronze_personnel');assert.ok(id);
    assert.equal(new Wrapper(p).getMtx(),200-price.finalPrice);
    assert.equal((await mcp('OpenCardPack',p,{cardPackItemId:id})).res.code,200);assert.equal(p.items[id],undefined);
    assert.equal(Object.values(p.items).filter(i=>i.templateId.startsWith('Worker.')).reduce((n,i)=>n+i.quantity,0),5);
});
test('Update 51 weapon, trap and survivor upgrades use authored level ceilings',async()=>{
    for(const template of ['Schematic.assault_auto_t02','Schematic.trap_wall_darts_wood_t02','Worker.workerbasic_t01']){
        const worker=template.startsWith('Worker.');const currency=worker?'AccountResource.personnelxp':'AccountResource.schematicxp';
        const p=profile({target:item(template),xp:item(currency,1000000)});const def=getItem(template);const max=def.Properties.MaxLevel;
        for(let level=1;level<max;level++){
            const r=await mcp(worker?'UpgradeWorker':'UpgradeItem',p,worker?{targetWorkerId:'target'}:{targetItemId:'target'});
            assert.equal(r.res.code,200);assert.equal(p.items.target.attributes.level,level+1);
        }
        const xp=p.items.xp.quantity;assert.equal((await mcp(worker?'UpgradeWorker':'UpgradeItem',p,worker?{targetWorkerId:'target'}:{targetItemId:'target'})).res.code,400);assert.equal(p.items.xp.quantity,xp);
    }
});
test('Update 51 backpack equipment levels and ammo round trip; actual trap template recognized',async()=>{
    const p=profile({weapon:item('Schematic.assault_auto_t02',1,{level:3}),trap:item('Schematic.trap_wall_darts_wood_t02',1,{level:4})}),t=profile();
    const weapon='/Game/Weapons/WeaponItemData/Assault/Assault_Auto_T02.Assault_Auto_T02';
    const path='/Game/Building/ItemData/Traps/Trap_Wall_Darts_Wood_T02.Trap_Wall_Darts_Wood_T02';
    const entries=[{path:weapon,count:1,slot:1,level:3,durability:72,loadedAmmo:12},{path,count:3,slot:-1,level:4,loadedAmmo:0}];
    assert.equal((await route('POST','zone/leave',p,{accountId,backpack:entries,materialCounts:[]},t)).code,200);
    const saved=Object.values(t.items);assert.equal(saved[0].attributes.level,3);assert.equal(saved[0].attributes.loadedAmmo,12);assert.equal(saved[1].attributes.level,4);assert.match(saved[1].templateId,/^Trap\./);
    const r=await route('GET','loadout/:accountId',p,{},t);assert.match(r.body,/schematic weapon assault_auto_t02 3/);assert.match(r.body,/schematic trap trap_wall_darts_wood_t02 4/);assert.ok(r.body.includes(`backpack ${weapon} 1 1 72 3 12`));assert.ok(r.body.includes(`backpack ${path} 3 -1 -1 4 0`));
});

test('void death in an outpost removes only the fallen hero, preserves validated vault and structures, and is replay safe',async()=>{
    const t=require('../common/world_info.json').missions[0];
    const m=t.availableMissions.find(x=>/MissionGen_TheOutpost_PvE_01\b/.test(x.missionGenerator));
    const meta={outpost:1,theaterId:t.theaterId,missionGuid:m.missionGuid};
    const path='/Game/Weapons/AmmoItemData/AmmoDataBulletsMedium.AmmoDataBulletsMedium';
    const pieces=[{path:'/Game/Building/ActorBlueprints/Player/Wood/L1/PBWA_W1_Solid.PBWA_W1_Solid_C',position:[1,2,3],rotation:[0,90,0],mirrored:false}];
    const items=[{path,count:40,durability:-1,level:1,loadedAmmo:0}];
    const p=profile({dead:item('Hero.class_commando',1,{hero_name:'Void Tester'}),next:item('Hero.class_ninja'),s:item('Schematic.ammo_bulletsmedium'),ammo:item('Ammo.ammodatabulletsmedium',10)},{defaultHeroId:'dead',limbo_outposts:{1:{Outpost_StorageVault:1,Outpost_HarvestingOptimizer:5}}});
    const theater=profile({},{limbo_outpost_builds:{2:pieces},limbo_outpost_storage:{2:items}});
    const body={accountId,deathHeroId:'dead',voidDeath:true,backpack:[],materialCounts:[{path,count:0}],outpostBuilds:{...meta,pieces},storageVault:{...meta,items}};
    assert.equal((await route('POST','zone/leave',p,{...body,voidDeath:'true'},theater)).code,400);
    assert.equal((await route('POST','zone/leave',p,{...body,voidDeath:false},theater)).code,400);
    assert.equal((await route('POST','zone/leave',p,{...body,storageVault:{...body.storageVault,outpost:2}},theater)).code,400);
    assert.ok(p.items.dead);assert.equal(theater.saved,undefined);
    assert.equal((await route('POST','zone/leave',p,body,theater)).code,200);
    assert.equal(p.items.dead,undefined);assert.ok(p.items.next&&p.items.s);assert.equal(p.stats.attributes.defaultHeroId,'next');
    assert.equal(p.stats.attributes.limbo_outposts[1].Outpost_HarvestingOptimizer,5);
    assert.deepEqual(p.stats.attributes.ot65_fallen_hero,{id:'dead',name:'Void Tester'});
    assert.deepEqual(theater.stats.attributes.limbo_outpost_builds,{1:pieces,2:pieces});
    assert.deepEqual(theater.stats.attributes.limbo_outpost_storage,{1:items,2:items});
    assert.equal((await route('POST','zone/leave',p,body,theater)).body.alreadyRemoved,true);
    assert.equal(p.saved,1);assert.equal(theater.saved,1);
});

test('Update 56 independent death poll is read-only, preserves pending named death until exact acknowledgment',async()=>{
    const p=profile({},{ot65_fallen_hero:{id:'dead-1',name:'Alex "Lucky" Jones'}});
    const read=()=>route('GET','fallen-notice/:accountId',p);
    const expected='dead-1:'+Buffer.from('Alex "Lucky" Jones','utf8').toString('hex');
    assert.equal((await read()).body,expected);assert.equal((await read()).body,expected);assert.equal(p.saved,undefined);
    assert.equal((await route('POST','fallen-ack/:accountId',p,{id:'wrong'})).code,409);assert.equal((await read()).body,expected);
    assert.equal((await route('POST','fallen-ack/:accountId',p,{id:'dead-1'})).code,200);assert.equal((await read()).body,'');assert.equal(p.saved,1);
    p.stats.attributes.ot65_fallen_hero={id:'dead-2',name:'Second Hero'};
    assert.equal((await read()).body,'dead-2:'+Buffer.from('Second Hero').toString('hex'));
    assert.equal((await route('POST','fallen-ack/:accountId',p,{id:'dead-1'})).code,409);
});

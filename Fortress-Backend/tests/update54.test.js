const {test}=require('node:test');const assert=require('node:assert/strict');
const v=require('../src/util/heroVariants'),policy=require('../src/util/heroVisual49');
test('crash-adjacent Soldier accessory is restored; observed exact failure is skipped without removing other variants',()=>{
 const id='commando_1_M_Med_Soldier_01_M_M_Head_05__a071';assert.equal(policy.allowed(id),true);assert.ok(v.valid('Hero.class_commando',1,id));assert.ok(v.pool('Hero.class_commando',1).includes(id));
 const render=require('../src/util/heroRender45');const report=render.parse(`${id}|native|SK_M_Med_Soldier_01`);assert.equal(render.eligibleExact(id,new Set(),report),false);assert.equal(render.eligibleExact('commando_1_M_Med_Soldier_01_M_M_Head_01',new Set(),report),true);
});
test('fallen notice endpoint acknowledges exact pending death only, and is idempotent',async()=>{
 const express=require('express'),Profile=require('../src/model/profile'),ot65=require('../src/routes/ot65');
 const accountId='b'.repeat(32);let saves=0;
 const p={items:{},stats:{attributes:{ot65_fallen_hero:{id:'dead-hero-1',name:'Test Hero'}}},markModified(){},async save(){saves++;}};
 const old=Profile.findOne;Profile.findOne=async q=>q.accountId===accountId?p:null;
 const app=express();app.use(express.json());ot65(app);
 const server=await new Promise(r=>{const s=app.listen(0,'127.0.0.1',()=>r(s));});
 const send=id=>fetch(`http://127.0.0.1:${server.address().port}/fortnite/api/game/v2/ot65/fallen-ack/${accountId}`,{method:'POST',headers:{'content-type':'application/json'},body:JSON.stringify({id})});
 try{assert.equal((await send('wrong')).status,409);assert.equal(saves,0);assert.equal((await send('dead-hero-1')).status,200);assert.equal(p.stats.attributes.ot65_fallen_hero.acknowledged,true);assert.equal(saves,1);assert.equal((await send('dead-hero-1')).status,200);assert.equal(saves,1);p.stats.attributes.ot65_fallen_hero={id:'dead-hero-2',name:'Another Hero'};assert.equal((await send('dead-hero-1')).status,409);assert.equal(saves,1);}finally{Profile.findOne=old;server.closeAllConnections();await new Promise(r=>server.close(r));}
});

const {test}=require('node:test');const assert=require('node:assert/strict');
const session=require('../src/util/localSession'),variants=require('../src/util/heroVariants');
const req=(id,ip='127.0.0.1')=>({socket:{remoteAddress:ip},user:{accountId:id}});
test('local active identity never guesses between accounts, rejects remote and expired identities',()=>{
 const a='a'.repeat(32),b='b'.repeat(32);session.remember(req(a),100);assert.equal(session.active(req(a),101),a);
 session.remember(req(b,'192.168.1.1'),100);assert.equal(session.active(req(a),101),a);assert.equal(session.active(req(a,'192.168.1.1'),101),'');
 session.remember(req(b),102);assert.equal(session.active(req(a),103),'');session.forget(b);assert.equal(session.active(req(a),104),a);assert.equal(session.active(req(a),1800101),'');
});
test('recruitment exhausts unique appearances without repeating for every class and gender',()=>{
 for(const c of ['commando','constructor','ninja','outlander'])for(const g of [1,2]){const t='Hero.class_'+c,pool=variants.pool(t,g),used=new Set();const count=new Set(pool.map(variants.modelFamily)).size;for(let i=0;i<count;i++){const v=variants.pickUnused(t,g,used,()=>0);assert.ok(!used.has(v));used.add(v);}assert.equal(used.size,count);const next=variants.pickUnused(t,g,used,()=>0);assert.ok(next);assert.ok(!new Set([...used].map(id=>variants.recruitmentKey(id))).has(variants.recruitmentKey(next)));}
});
test('native offline purchase endpoint grants the chosen pack to the authenticated local profile',async()=>{
 const express=require('express'),Profile=require('../src/model/profile'),Wrapper=require('../src/util/ProfileWrapper');
 const configure=require('../src/express').configureBodyParsers,ot65=require('../src/routes/ot65');
 const a='c'.repeat(32),p={profileId:'profile0',accountId:a,items:{},stats:{attributes:{}},markModified(){},async save(){this.saved=(this.saved||0)+1;}};
 const original=Profile.findOne,old=process.env.OT65_DEBUG_VBUCKS;process.env.OT65_DEBUG_VBUCKS='1';
 Profile.findOne=async q=>q.accountId===a&&q.profileId==='profile0'?p:null;session.remember(req(a));
 const app=express();configure(app);ot65(app);const server=await new Promise(r=>{const s=app.listen(0,'127.0.0.1',()=>r(s));});
 const post=offerId=>fetch(`http://127.0.0.1:${server.address().port}/fortnite/api/game/v2/ot65/debug-vbucks/active`,{method:'POST',headers:{'content-type':'application/json'},body:JSON.stringify({offerId})});
 try{let response=await post('E2BD4F70498AF13ADAA071B04F885292');assert.equal(response.status,200);assert.equal((await response.json()).quantity,1000);assert.equal(new Wrapper(p).getMtx(),1000);assert.equal(p.saved,1);response=await post('invalid');assert.equal(response.status,400);assert.equal(p.saved,1);session.forget(a);response=await post('E2BD4F70498AF13ADAA071B04F885292');assert.equal(response.status,403);assert.equal(p.saved,1);}
 finally{Profile.findOne=original;session.forget(a);if(old===undefined)delete process.env.OT65_DEBUG_VBUCKS;else process.env.OT65_DEBUG_VBUCKS=old;server.closeAllConnections();await new Promise(r=>server.close(r));}
});

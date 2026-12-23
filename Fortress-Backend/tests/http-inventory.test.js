const {test} = require('node:test');
const assert = require('node:assert/strict');
const express = require('express');
const {configureBodyParsers} = require('../src/express');
const Profile = require('../src/model/profile');
const ot65 = require('../src/routes/ot65');
test('native 4996-entry body reaches actual Express endpoint and persists ammo',async()=>{
    const accountId='b'.repeat(32);
    const p={items:{ammo:{templateId:'Ammo.ammodatabulletsmedium',quantity:10,attributes:{}}},stats:{attributes:{}},markModified(){},async save(){this.saved=true;}};
    const t={items:{},markModified(){},async save(){this.saved=true;}};
    const original=Profile.findOne;Profile.findOne=async q=>q.profileId==='theater0'?t:p;
    const app=express();configureBodyParsers(app);ot65(app);
    const server=await new Promise(resolve=>{const s=app.listen(0,'127.0.0.1',()=>resolve(s));});
    try {
        const materials=Array.from({length:4996},()=>({path:'/Game/Weapons/AmmoItemData/AmmoDataBulletsMedium.AmmoDataBulletsMedium',delta:0}));materials[0].delta=5;
        const body=JSON.stringify({accountId,materials,backpack:[]});assert.ok(Buffer.byteLength(body)>102400);
        const res=await fetch(`http://127.0.0.1:${server.address().port}/fortnite/api/game/v2/ot65/zone/leave`,{method:'POST',headers:{'content-type':'application/json'},body});
        assert.equal(res.status,200);assert.equal((await res.json()).ok,true);assert.equal(p.items.ammo.quantity,15);assert.ok(p.saved);
    } finally {Profile.findOne=original;server.closeAllConnections();await new Promise(r=>server.close(r));}
});

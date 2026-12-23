"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const { protectedId, remember, isStriker } = require("../src/util/starterStriker");
const striker = () => ({templateId:"Schematic.assault_auto_t02",quantity:1});
const profile = items => ({items,stats:{attributes:{}},markModified(){}});
test("legacy migration protects only first Striker, not later copies",()=>{
    const p=profile({old:striker(),new:striker()});
    assert.equal(protectedId(p),"old"); assert.equal(remember(p),true);
    assert.equal(remember(p),false); assert.notEqual(protectedId(p),"new");
    p.items={new:p.items.new,old:p.items.old}; assert.equal(protectedId(p),"old");
    delete p.items.new;assert.equal(protectedId(p),"old");
});
test("non-Strikers are never protected by this rule",()=>{
    const p=profile({other:{templateId:"Schematic.rifle"}});
    assert.equal(protectedId(p),null);assert.equal(remember(p),false);assert.equal(isStriker(p.items.other),false);
});

test("recycle handler denies only the starter ID and refunds cheap common recipe", async()=>{
    const {getItem}=require("../src/util/gameData");
    const recycle=require("../src/routes/mcp/client/RecycleItem");
    const p=profile({old:{...striker(),attributes:{level:1}},later:{...striker(),attributes:{level:1}}});
    p.save=async()=>{};
    const response=()=>({code:200,status(code){this.code=code;return this;},json(body){this.body=body;return this;}});
    const request=id=>({body:{targetItemId:id},mcp:{profileChanges:[]}});
    let res=response();await recycle.handle(request("old"),res,p);assert.equal(res.code,403);
    res=response();await recycle.handle(request("later"),res,p);assert.equal(res.code,200);assert.equal(p.items.later,undefined);assert.ok(p.items.old);
    const counts=getItem("Schematic.assault_auto_t02").Properties.Requirements.map(r=>r.Count);
    assert.deepEqual(counts,[2,1,1]);
});

test("a missing original grant never transfers protection to a later copy",()=>{
    const p=profile({old:striker(),later:striker()});remember(p);delete p.items.old;
    assert.equal(protectedId(p),null);assert.equal(remember(p),false);
});

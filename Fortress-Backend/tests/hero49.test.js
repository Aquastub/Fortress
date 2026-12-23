const {test}=require('node:test');const assert=require('node:assert/strict');
const v=require('../src/util/heroVariants'),policy=require('../src/util/heroVisual49'),pairs=require('../src/util/heroPairCatalog.json'),raw=require('../src/util/heroRaw43.json'),acc=require('../src/util/heroAccessories42.json'),emotes=require('../src/util/heroEmotes49');
const all=['commando','constructor','ninja','outlander'].flatMap(c=>[1,2].flatMap(g=>v.pool('Hero.class_'+c,g)));
test('all active candidates restore faces and accessories while preserving confirmed mannequin exclusions',()=>{
 assert.equal(all.length,2357);assert.ok(all.every(policy.allowed));
 for(const id of Object.keys(pairs)){const [c,g]=id.split('_');if(!policy.allowed(id)){assert.ok(!all.includes(id));assert.ok(v.valid('Hero.class_'+c,+g,id),id);}}
 for(const body of ['MPR_SK_L_MALE_Base','MPR_SK_L_MALE_Base_Modified','M_L_Body_01','MPR_M_Med_Soldier_Naked','MPR_SK_S_MALE_Base'])assert.ok(!all.some(id=>pairs[id][0]===body));
 assert.ok(new Set(all.filter(id=>pairs[id][0]==='F_SML_Outlander').map(id=>pairs[id][1])).size>1);
 assert.ok(all.filter(id=>/holster|minigun|gatling/i.test(acc[id]||'')).every(id=>pairs[id][0]==='M_Med_Soldier_01'));
 assert.ok(new Set(all.filter(id=>pairs[id][0]==='M_M_Body_01').map(id=>pairs[id][1])).size>1);
 assert.ok(all.some(id=>pairs[id][0]==='F_SML_Scavenger'));assert.ok(all.some(id=>pairs[id][0]==='F_S_PartyGown'));assert.ok(all.some(id=>pairs[id].join('|')==='F_S_PartyGown|F_S_Head11'));
 assert.ok(Object.keys(raw).filter(id=>all.includes(id)).length===6);
});
test('emote mailbox validates exact commands, isolates accounts and expires without persistence',()=>{
 const a='a'.repeat(32),b='b'.repeat(32);assert.equal(emotes.submit(a,'/dance now',100),false);assert.equal(emotes.submit('bad','/dance',100),false);
 assert.equal(emotes.submit(a,' /DANCE ',100),true);assert.equal(emotes.peek(a,101).kind,'dance');assert.equal(emotes.peek(b,101),null);
 assert.equal(emotes.submit(b,'/ridethepony',102),true);assert.equal(emotes.peek(b,103).kind,'ridethepony');assert.equal(emotes.peek(a,20101),null);
});

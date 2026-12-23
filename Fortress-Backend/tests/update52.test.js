const {test}=require('node:test'),assert=require('node:assert/strict');
const {packRewards}=require('../src/util/packLoot'),{getItem}=require('../src/util/gameData'),voice=require('../src/util/heroVoice52');
test('bronze survivor pack rarity buckets are independent of variant counts',()=>{
 let state=12345;const random=()=>{state=(Math.imul(state,1664525)+1013904223)>>>0;return state/4294967296;};
 const counts={};for(let i=0;i<10000;i++){const loot=packRewards('CardPack.cardpack_bronze_personnel',random);assert.equal(loot.length,5);for(const x of loot){const rarity=getItem(x.templateId).Properties?.Rarity?.split('::').pop()||'Ordinary';counts[rarity]=(counts[rarity]||0)+1;}}
 assert.ok(counts.Masterwork>50&&counts.Masterwork<160,JSON.stringify(counts));assert.ok(counts.Elegant>300&&counts.Elegant<500,JSON.stringify(counts));assert.ok(counts.Handmade+counts.Ordinary>36000,JSON.stringify(counts));console.log('bronze personnel rolls:',counts);
});
test('voice assignments are bounded, stored when present, and stable for old heroes',()=>{for(let i=0;i<1000;i++){const p=voice.newPitch();assert.ok(p>=90&&p<=110);assert.equal(voice.pitchFor({attributes:{ot65_voice_pitch:p}},'id'),p);assert.equal(voice.pitchFor({},String(i)),voice.pitchFor({},String(i)));}assert.equal(voice.pitchFor({attributes:{ot65_voice_pitch:900}},'id'),voice.pitchFor({},'id'));});

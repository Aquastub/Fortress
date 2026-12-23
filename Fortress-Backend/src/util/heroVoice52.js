const {randomInt,createHash}=require('node:crypto');
// Percent multiplier, independent of appearance and class. Old heroes get a
// stable ID-derived value without rewriting an existing profile on read.
function newPitch(items={},templateId=''){
    const counts=Array(21).fill(0);
    for(const [id,hero] of Object.entries(items)) {
        if(hero?.templateId!==templateId) continue;
        counts[pitchFor(hero,id)-90]++;
    }
    const least=Math.min(...counts), available=counts.flatMap((n,i)=>n===least?[i+90]:[]);
    const used=counts.flatMap((n,i)=>n?[i+90]:[]);
    if(least===0 && used.length){
        const distance=p=>Math.min(...used.map(v=>Math.abs(p-v)));
        const farthest=Math.max(...available.map(distance));
        const spread=available.filter(p=>distance(p)===farthest);
        return spread[randomInt(spread.length)];
    }
    return available[randomInt(available.length)];
}
function pitchFor(hero,id){const p=hero?.attributes?.ot65_voice_pitch;return Number.isInteger(p)&&p>=90&&p<=110?p:90+createHash('sha256').update(String(id||'')).digest().readUInt32LE(0)%21;}
module.exports={newPitch,pitchFor};

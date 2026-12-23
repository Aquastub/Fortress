const crypto = require('crypto');
const {getItem, getAllItems} = require('./gameData');
const pool = [
 ['AccountResource.poweritemdata', 100], ['AccountResource.manufacturingpartsitemdata', 100],
 ['AccountResource.constructionplans_base', 1], ['AccountResource.constructionplans_advanced', 1],
 ['AccountResource.upgradeplans', 1], ['Worker.workerbasic_t01', 1],
 ...getAllItems('Schematic').filter(i => /_t0[123]$/.test(i.templateId) && /FortWeapon(?:Melee|Ranged)ItemDefinition|FortTrapItemDefinition/.test(i.Properties?.Result?.ObjectName || '') && !/test|prototype|debug/.test(i.templateId)).sort((a,b)=>a.templateId.localeCompare(b.templateId)).map(i=>[i.templateId,1])
].filter(([id])=>getItem(id));
// One base-resource/plan/worker bonus or one schematic, balanced by category rather than item count.
function dailyBonus(theaterId, missionGuid, date = new Date()) {
 const day = date.toISOString().slice(0,10);
 const hash = crypto.createHash('sha256').update(`${day}:${theaterId}:${missionGuid}`).digest();
 const regular = pool.filter(([id])=>!id.startsWith('Schematic.'));
 const schematics = pool.filter(([id])=>id.startsWith('Schematic.'));
 const group = hash[0] % 4 === 0 && schematics.length ? schematics : regular;
 const [id, quantity] = group[hash.readUInt32LE(1)%group.length];
 return {itemType:id.replace('.',':'), quantity};
}
function displayedRewards(mission, theaterId, date = new Date()) {
 const base = mission.missionRewards || {items:[]};
 if (/TheOutpost_|Onboarding_/.test(mission.missionGenerator || '')) return base;
 return {...base, items:[...(base.items || []),dailyBonus(theaterId,mission.missionGuid,date)]};
}
module.exports={dailyBonus,displayedRewards};

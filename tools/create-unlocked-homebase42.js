// Offline test-save creator. Reads an explicit profile snapshot, never saves
// through the database and never writes inside any backend data directory.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const data = require('../Limbo-Backend/src/util/gameData');
const {getAllItems, generateAttributes, getItem} = data;
function makeUnlocked(source) {
    if (source?.profileId !== 'profile0' || !source.accountId || !source._id || !source.items || !source.stats?.attributes) {
        throw new Error('Expected an existing OT6.5 profile0 snapshot');
    }
    const save = structuredClone(source);
    const index = new Map(Object.entries(save.items).map(([id,item])=>[item.templateId.toLowerCase(),{id,item}]));
    function ensure(templateId, quantity = 1) {
        const key = templateId.toLowerCase();
        if (index.has(key)) return index.get(key);
        const id = crypto.randomUUID();
        const item = {templateId, attributes: generateAttributes(templateId), quantity};
        save.items[id] = item;
        const entry = {id,item}; index.set(key, entry); return entry;
    }
    const visible = getAllItems('MyFortBuilding').filter(d=>!d.Properties?.bHideInUI && d.Properties?.StaticGameplayEffectsByLevel?.length);
    for (const definition of visible) {
        const {item} = ensure(definition.templateId);
        item.attributes.level = definition.Properties.StaticGameplayEffectsByLevel.length;
        item.attributes.buildingState = 'Idle';
        item.attributes.item_seen = true; item.attributes.bItemSeen = 1;
    }
    // Connect actual subbuilding definitions to their built parent (where present).
    for (const definition of visible) {
        const parent = index.get(definition.templateId.toLowerCase());
        for (const entry of definition.Properties?.SubBuildingsWithIcons || []) {
            const name = entry.SubBuilding?.ObjectName?.match(/'([^']+)'/)?.[1];
            const child = name && index.get(('MyFortBuilding.'+name).toLowerCase());
            if(child && !getItem(child.item.templateId)?.Properties?.bHideInUI) child.item.attributes.parentBuildingId = parent.id;
        }
    }
    // The supplied profile already finished onboarding. Also support an earlier
    // snapshot without forcing arbitrary campaign or outpost quest completion.
    for (const id of ['Quest.homebaseonboarding','Quest.outpostquest_t1_l1','Quest.homebaseonboardingafteroutpost']) {
        const def = getItem(id); if (!def) continue;
        const {item} = ensure(def.templateId);
        for (const objective of def.Properties?.Objectives || []) {
            const stat = objective.ObjectiveStatHandle?.RowName;
            if(stat) item.attributes['completion_'+stat.toLowerCase()] = Math.max(Number(item.attributes['completion_'+stat.toLowerCase()]) || 0,Number(objective.Count)||0);
        }
        Object.assign(item.attributes,{quest_state:'Claimed',state:'Claimed',bAllObjectivesComplete:true,last_state_change_time:new Date().toISOString()});
    }
    const stats=save.stats.attributes;
    if(!stats.homebase?.townName) stats.homebase={townName:'Hero Test Base',flagPattern:0,flagColor:0};
    const heroCount=Object.values(save.items).filter(x=>x.templateId.startsWith('Hero.')).length;
    const gameplay = Array.isArray(stats.gameplay_stats) ? stats.gameplay_stats : [];
    for(const [statName,statValue] of [['homebase_personalized',1],['homebase_builtbuilding',visible.length],['homebase_recruitedhero',heroCount]]) {
        const entry=gameplay.find(x=>x.statName===statName);
        if(entry) entry.statValue=Math.max(Number(entry.statValue)||0,statValue);else gameplay.push({statName,statValue});
    }
    stats.gameplay_stats=gameplay;
    // Test funds only on this detached snapshot. Keep existing higher balances.
    for (const def of getAllItems('AccountResource')) {
        const minimum=/xp$/i.test(def.templateId)?1000000:/plans/i.test(def.templateId)?1000:100000;
        const {item}=ensure(def.templateId,minimum);
        item.quantity=Math.max(Number(item.quantity)||0,minimum);
    }
    save.rvn=(Number(save.rvn)||0)+1;
    save.commandRevision=(Number(save.commandRevision)||0)+1;
    stats.commandRevision=save.commandRevision;
    save.updated=new Date().toISOString();
    return {save,visibleCount:visible.length};
}
if(require.main===module) {
    const [input,output]=process.argv.slice(2);
    if(!input||!output) throw new Error('Usage: node tools/create-unlocked-homebase42.js snapshot.json new-save.json');
    const out=path.resolve(output);
    const actual = path.join(fs.realpathSync(path.dirname(out)), path.basename(out));
    const segments = actual.toLowerCase().split(path.sep);
    if(segments.some((x,i)=>x==='limbo-backend'&&segments[i+1]==='data'))throw new Error('Refusing to write inside backend data');
    if(path.resolve(input)===out)throw new Error('Refusing to overwrite source');
    const {save,visibleCount}=makeUnlocked(JSON.parse(fs.readFileSync(input,'utf8')));
    fs.writeFileSync(out,JSON.stringify(save,null,2)+'\n',{flag:'wx'});
    console.log(`Created detached profile: ${visibleCount} visible buildings maxed, test funds provisioned.`);
}
module.exports={makeUnlocked};

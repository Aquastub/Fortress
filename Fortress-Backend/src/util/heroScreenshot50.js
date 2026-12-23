// Resolve the two photographed heroes against the live roster, rather than
// guessing a face from hair colour or disabling an entire legacy head.
const fs = require('node:fs');
const path = require('node:path');
const pairs = require('./heroPairCatalog.json');
const {parsePairs} = require('./heroPairPolicy');
const render = require('./heroRender45');
const named = new Set(['summer "bees" rodriguez','ellie "dead" king']);
const normal = value => String(value || '').replace(/[“”]/g,'"').trim().replace(/\s+/g,' ').toLowerCase();
function observedPairs(items, observations) {
    const result = new Set();
    for (const hero of Object.values(items || {})) {
        if (!/^Hero\.class_outlander$/i.test(hero?.templateId || '') || !named.has(normal(hero.attributes?.hero_name))) continue;
        const assigned = hero.attributes?.ot65_variant;
        if (typeof assigned !== 'string' || !assigned.startsWith('outlander_2_') || !pairs[assigned]) continue;
        const records = observations.get(assigned)?.resolved;
        const resolved = [...(records || [])].filter(id => id.startsWith('outlander_2_') && pairs[id]);
        // If a known substitution occurred, the screenshot identifies the
        // rendered pair, not the assigned face. Keep all observed candidate pairs.
        for (const id of resolved.length ? resolved : [assigned]) result.add(pairs[id].join('|'));
    }
    return result;
}
function learn(items, observations = render.read(), file = process.env.OT65_HERO_PAIR_EXCLUSIONS || path.resolve(__dirname,'../../../out/hero-pair-exclusions.txt')) {
    const discovered = observedPairs(items,observations);
    if (!discovered.size) return [];
    try {
        let existing='';try {existing=fs.readFileSync(file,'utf8');} catch(e) {if(e.code!=='ENOENT')throw e;}
        const old=parsePairs(existing), added=[...discovered].filter(pair=>!old.has(pair));
        if (!added.length) return [];
        fs.mkdirSync(path.dirname(file),{recursive:true});
        fs.appendFileSync(file,(existing&&!existing.endsWith('\n')?'\n':'')+added.join('\n')+'\n','utf8');
        console.log(`[hero50] blocked photographed female Outlander pairs: ${added.join(', ')}`);
        return added;
    } catch(e) {console.warn(`[hero50] could not save appearance exclusions: ${e.message}`);return [];}
}
module.exports={observedPairs,learn};

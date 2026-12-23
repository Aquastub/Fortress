// A local pair exclusion is not a profile mutation. Keep the saved variant IDs valid.
const fs = require('fs');
const path = require('path');
const catalog = require('./heroPairCatalog.json');
const validName = s => /^[A-Za-z0-9_]{1,128}$/.test(s);
function parsePairs(text){
    const result = new Set();
    for (const line of String(text).split(/\r?\n/)) {
        const parts = line.split('|');
        if (parts.length === 2 && parts.every(validName)) result.add(parts.join('|'));
    }
    return result;
}
function excludedPairs(file=process.env.OT65_HERO_PAIR_EXCLUSIONS || path.resolve(__dirname,'../../../out/hero-pair-exclusions.txt')){
    try { return parsePairs(fs.readFileSync(file,'utf8')); } catch { return new Set(); }
}
function isExcluded(id,pairs){return !!catalog[id] && pairs.has(catalog[id].join('|'));}
module.exports={parsePairs,excludedPairs,isExcluded,validName};

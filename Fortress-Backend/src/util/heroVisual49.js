// Update 55: keep every authored face/part combination eligible. Only the
// confirmed blank mannequin bodies and the previously requested misplaced
// leg attachment rule remain filtered. Legacy alias IDs remain readable.
const pairs = require('./heroPairCatalog.json');
const raw = require('./heroRaw43.json');
const accessories = require('./heroAccessories42.json');
const unfinished = new Set(['MPR_SK_L_MALE_Base','MPR_SK_L_MALE_Base_Modified','M_L_Body_01','MPR_SK_S_MALE_Base','MPR_M_Med_Soldier_Naked']);
function allowed(id) {
    const pair = pairs[id];
    if (!pair) return false;
    const [body] = pair;
    if (unfinished.has(body)) return false;
    if (raw[id] && /Player_(Large|Small)_Apose/i.test(raw[id].mesh)) return false;
    if (/holster|minigun|gatling/i.test(accessories[id] || '') && body !== 'M_Med_Soldier_01') return false;
    return true;
}
module.exports = {allowed};

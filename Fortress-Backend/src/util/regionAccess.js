const {completedLevel}=require('./outposts');
const ids=['33A2311D4AE64B361CCE27BC9F313C8B','D477605B4FA48648107B649CE97FCF27','E6ECBD064B153234656CB4BDE6743870','D9A801C5444D1C74D1B7DAB5C7C12C5B'];
const power=[0,15,40,70]; // provisional, not verified OT6.5 thresholds
function maxRegion(profile) { let n=1; while(n<4 && completedLevel(profile,n)>=6) n++; return n; }
function regionOf(id){return ids.indexOf(id)+1;}
function applyRequirements(world){for(const t of world.theaters){const n=regionOf(t.uniqueId);if(!n)continue;const min=power[n-1];t.runtimeInfo.requirements={...t.runtimeInfo.requirements,personalPowerRating:min,partyPowerRating:min};for(const tile of t.tiles){tile.requirements={...tile.requirements,personalPowerRating:min,partyPowerRating:min};}}}
module.exports={maxRegion,regionOf,applyRequirements};

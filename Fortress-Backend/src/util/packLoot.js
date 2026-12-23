const {getAllItems,getItem} = require('./gameData');
// These are reconstruction weights, NOT recovered original server-side odds.
const rarityWeights = {Handmade:36,Ordinary:30,Sturdy:24,Quality:15,Fine:8,Elegant:4,Masterwork:2,Epic:1,Legendary:0.35,Badass:0.15};
const upgradeWeights = {...rarityWeights, Sturdy:50,Quality:30,Fine:12,Elegant:5,Masterwork:2,Epic:0.65,Legendary:0.25,Badass:0.10};
const rarityOrder=['Handmade','Ordinary','Sturdy','Quality','Fine','Elegant','Masterwork','Epic','Badass','Legendary'];
function effectiveRarity(item,def){
 const a=item.Properties?.Rarity?.split('::').pop()||'Handmade', b=def.Properties?.Rarity?.split('::').pop()||'Handmade';
 return rarityOrder[Math.max(0,rarityOrder.indexOf(a),rarityOrder.indexOf(b))];
}
const results = new Map([...getAllItems('Weapon'),...getAllItems('Trap')].map(i=>[i.Name.toLowerCase(),i]));
const schematics = getAllItems('Schematic').map(item=>{
 const p=item.Properties, result=p?.Result?.ObjectName?.match(/'([^']+)'$/)?.[1];
 const row=p?.LevelToXpHandle?.RowName?.match(/^(\d+)_(Common|Uncommon|Rare)$/);
 const def=result&&results.get(result.toLowerCase());
 return row&&def&&p.LevelToSacrificeXpHandle&&!/test|prototype|debug/.test(item.templateId)?{item,def,tier:Number(row[1]),quality:row[2],rarity:effectiveRarity(item,def)}:null;
}).filter(Boolean);
const workers=getAllItems('Worker');
// Reconstruction odds, not claimed to be Epic's original server-side rates.
// Named high-tier manager variants must not multiply their rarity's chance.
const bronzePersonnelWeights = Object.freeze({Handmade:45,Ordinary:30,Sturdy:15,Quality:7,Fine:2,Elegant:0.8,Masterwork:0.2});
function workerRarity(worker) { return worker.Properties?.Rarity?.split('::').pop() || 'Ordinary'; }
const bronzePersonnelGroups = Object.entries(bronzePersonnelWeights).map(([rarity,weight])=>({weight,items:workers.filter(w=>workerRarity(w)===rarity)})).filter(b=>b.items.length);
function rollBronzePersonnel(random) {
 const groups=bronzePersonnelGroups;
 let x=random()*groups.reduce((sum,b)=>sum+b.weight,0);
 const bucket=groups.find(b=>(x-=b.weight)<0)||groups.at(-1);
 return bucket?pick(bucket.items,random):null;
}
const pick=(a,r)=>a.length?a[Math.min(a.length-1,Math.floor(r()*a.length))]:null;
function rollSchematic(random=Math.random,packTemplate='',pool=schematics) {
 const weights=/^CardPack\.cardpack_bronze(?:_|$)/i.test(packTemplate)?upgradeWeights:rarityWeights;
 const groups=new Map();
 for(const row of pool){if(!groups.has(row.rarity))groups.set(row.rarity,[]);groups.get(row.rarity).push(row.item);}
 const buckets=[...groups].map(([rarity,items])=>({items,weight:weights[rarity]??0.1}));
 if(!buckets.length)return null;
 let x=random()*buckets.reduce((n,b)=>n+b.weight,0);
 return pick((buckets.find(b=>(x-=b.weight)<0)||buckets.at(-1)).items,random);
}
function resourcePack(template) {
 const match=/^CardPack\.zonecardpack_resources_(power|parts|schematicxp|personnelxp)_t(\d+)$/i.exec(template);
 if(!match)return null;
 const ids={power:'poweritemdata',parts:'manufacturingpartsitemdata',schematicxp:'schematicxp',personnelxp:'personnelxp'};
 const tier=Number(match[2]);if(tier<1||tier>20)return null;
 return {templateId:'AccountResource.'+ids[match[1].toLowerCase()],quantity:250*tier};
}
const grant=(item,quantity=1)=>({templateId:item.templateId,quantity});
function packRewards(template,random=Math.random){
 if(!getItem(template))return null;
 const resource=resourcePack(template);if(resource)return [resource];
 let m;
 if((m=/^CardPack\.zonecardpack_resources_mtx_boost(10|50|100)$/i.exec(template)))return [{templateId:'Currency.mtxcomplimentary',quantity:Number(m[1])}];
 if((m=/^CardPack\.cardpack_schematic_t(\d+)(?:_(rare|uncommon))?$/i.exec(template))){
  const pool=schematics.filter(s=>s.tier===Number(m[1])&&(!m[2]||s.quality.toLowerCase()===m[2].toLowerCase()));
  const item=rollSchematic(random,template,pool);return item?[grant(item)]:null;
 }
 if((m=/^CardPack\.cardpack_(worker|manager)_t(\d+)$/i.exec(template))){
  const manager=m[1].toLowerCase()==='manager';
  const item=pick(workers.filter(w=>!!w.Properties.bIsManager===manager&&new RegExp(`_T${m[2]}$`,'i').test(w.Name)),random);
  return item?[grant(item)]:null;
 }
 if((m=/^CardPack\.zonecardpack_personnel_t(\d+)$/i.exec(template))){
  // The actual rescue pack tier-to-personnel mapping is server-side; nearest original basic survivor tier.
  const tier=Math.min(5,Math.max(1,Math.ceil(Number(m[1])/4)));
  const item=getItem(`Worker.workerbasic_t0${tier}`);return item?[grant(item)]:null;
 }
 if(/^CardPack\.zonecardpack_outpost_stormshieldamplifier$/i.test(template))return [grant(getItem('Schematic.outpostupgrade_stormshieldamplifier'))];
 if(!(m=/^CardPack\.cardpack_(bronze|silver|gold|rare|jackpot)(?:_(melee|ranged|weapons|traps|personnel|xp|super))?$/i.exec(template)))return null;
 const grade=m[1].toLowerCase(),kind=(m[2]||'').toLowerCase();
 if(kind==='xp')return ['schematicxp','personnelxp'].map(id=>({templateId:'AccountResource.'+id,quantity:{bronze:250,silver:500,gold:1000}[grade]||250}));
 if(kind==='personnel'){
  const count=grade==='rare'?10:5;const out=[];
  if(grade==='rare'){const manager=pick(workers.filter(w=>w.Properties.bIsManager&&w.Properties.LevelToXpHandle?.RowName==='10_Rare'),random);if(!manager)return null;out.push(grant(manager));}
  while(out.length<count){const worker=grade==='bronze'?rollBronzePersonnel(random):pick(workers,random);if(!worker)return null;out.push(grant(worker));}return out;
 }
 const pool=schematics.filter(s=>!kind||kind==='super'||kind==='weapons'&&s.def.prefix==='Weapon'||kind==='melee'&&s.def.Type==='FortWeaponMeleeItemDefinition'||kind==='ranged'&&s.def.Type==='FortWeaponRangedItemDefinition'||kind==='traps'&&s.def.prefix==='Trap');
 const out=[];const count=grade==='rare'?5:6;
 if(grade==='rare'){
  const guaranteed=rollSchematic(random,template,pool.filter(s=>['Masterwork','Epic','Badass','Legendary'].includes(s.rarity)));
  if(!guaranteed)return null;out.push(grant(guaranteed));
 }
 while(out.length<count){const item=rollSchematic(random,template,pool);if(!item)return null;out.push(grant(item));}return out;
}
module.exports={rollSchematic,resourcePack,packRewards,schematics};

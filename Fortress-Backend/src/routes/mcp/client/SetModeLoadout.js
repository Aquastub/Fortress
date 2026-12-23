const ProfileWrapper = require('../../../util/ProfileWrapper');
const {field,normalize,selectionFrom} = require('../../../util/gadgets');
function merge(list,value) {
    const result=Array.isArray(list)?list.map(x=>normalize(x)||x):[];
    const index=result.findIndex(x=>String(field(x,'loadoutName')).toLowerCase()===value.loadoutName.toLowerCase());
    if(index<0) result.push(value); else result[index]={...result[index],...value};
    return result;
}
module.exports={name:'SetModeLoadout',handle:async(req,res,profile)=>{
    const body=req.body||{};
    const heroId=field(body,'heroId');
    const {mode,hero:heroMode}=selectionFrom(body);
    const validHero=heroMode&&profile.items[heroId]?.templateId?.startsWith('Hero.');
    if(!mode&&!validHero)return res.status(400).json({error:'invalid_loadout'});
    const w=new ProfileWrapper(profile);
    if(validHero)w.updateAttribute(heroId,'mode_loadouts',merge(profile.items[heroId].attributes.mode_loadouts,heroMode),req.mcp.profileChanges);
    // A hero-only gadget edit is also the latest account-wide selection for that mode.
    let next=mode;
    if(validHero&&Array.isArray(heroMode.selectedGadgets)&&(!mode||!Array.isArray(mode.selectedGadgets))) {
        next={...(mode||{}),loadoutName:mode?.loadoutName||heroMode.loadoutName,selectedGadgets:heroMode.selectedGadgets};
    }
    if(next){
        const modes=merge(profile.stats.attributes.mode_loadouts,next);
        w.updateStat('mode_loadouts',modes,req.mcp.profileChanges);
        Object.assign(req.mcp.profileChanges[req.mcp.profileChanges.length-1],{name:'mode_loadouts',value:modes});
        console.log('[OT6.5] saved lobby gadget selection:',next.loadoutName,Array.isArray(next.selectedGadgets)?JSON.stringify(next.selectedGadgets):'unchanged');
    }
    await profile.save();
}};

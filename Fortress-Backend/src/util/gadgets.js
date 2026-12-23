// Normalize the original FortSavedModeLoadout fields; never keep two spellings of a known field.
const field = (obj, ...names) => {
    if (!obj || typeof obj !== 'object') return undefined;
    for (const name of names) {
        if (Object.prototype.hasOwnProperty.call(obj,name)) return obj[name];
        const key = Object.keys(obj).find(k => k.toLowerCase() === name.toLowerCase());
        if (key !== undefined) return obj[key];
    }
};
function normalize(value, fallbackName) {
    const name=field(value,'loadoutName') ?? fallbackName;
    if (!value || typeof value!=='object' || Array.isArray(value) || typeof name !== 'string' || !name.length) return null;
    const result=Object.fromEntries(Object.entries(value).filter(([k])=>!['loadoutname','selectedgadgets'].includes(k.toLowerCase())));
    result.loadoutName=name;
    const slots=field(value,'selectedGadgets');
    if (Array.isArray(slots)) result.selectedGadgets=slots;
    return result;
}
function pick(list) {
    const modes=(Array.isArray(list)?list:[]).map(x=>normalize(x)).filter(x=>x&&Array.isArray(x.selectedGadgets)&&!/pvp/i.test(x.loadoutName));
    return modes.find(x=>/pve|campaign|default/i.test(x.loadoutName))||modes[0];
}
function nameOf(gadget,depth=0) {
    if (typeof gadget==='string') return gadget;
    if(!gadget || depth>2) return undefined;
    for(const key of ['gadgetPersistentName','gadgetName','itemId','templateId','assetPath','gadget','name','plainNameString']) {
        const v=field(gadget,key);
        if(typeof v==='string' && v && !/^none$/i.test(v)) return v;
        if(v && typeof v==='object') {const name=nameOf(v,depth+1);if(name) return name;}
    }
}
function selectionFrom(body) {
    const mode=normalize(field(body,'modeLoadout'),field(body,'loadoutName'));
    const hero=normalize(field(body,'heroModeLoadout'),mode?.loadoutName||field(body,'loadoutName'));
    const direct=normalize({loadoutName:field(body,'loadoutName'),selectedGadgets:field(body,'selectedGadgets')},mode?.loadoutName||hero?.loadoutName);
    const directSelection=Array.isArray(direct?.selectedGadgets)?direct:null;
    return {mode:mode||directSelection,hero:hero||(field(body,'heroId')?directSelection:null)};
}
module.exports={field,normalize,pick,nameOf,selectionFrom};

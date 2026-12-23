const {getTable, getItem} = require('./gameData');
const {charge} = require('./buildCosts');
function price(templateId, level) {
    const name = templateId.split('.')[1];
    const row = Object.values(getTable('MyFortBuildingUpgrades').Rows).find(r => r.BuildingName === name && r.BuildingLevel === level);
    if (!row) return null;
    const debits = [];
    for (const [field, id] of [['CostPower','poweritemdata'], ['CostManufacturingParts','manufacturingpartsitemdata']])
        if (row[field] > 0) debits.push({templateId:'AccountResource.'+id, quantity:row[field]});
    for (const part of (row.RequiredItems || '').split(';').filter(Boolean)) {
        const [asset, count] = part.split('=');
        const item = getItem(asset.split('.').pop());
        if (!item || !Number.isSafeInteger(Number(count)) || Number(count) <= 0) return null;
        debits.push({templateId:item.templateId, quantity:Number(count)});
    }
    if (row.CostSupplies || row.CostFood) return null;
    return debits;
}
function pay(profile, templateId, level) {
    const debits = price(templateId, level);
    if (!debits) return {error:'no_material_price'};
    const changes = debits.length ? charge(profile, debits) : [];
    return changes === null ? {error:'insufficient_materials', needed:debits} : {changes};
}
module.exports = {price,pay};

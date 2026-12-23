const {getAllItems,getItem} = require('./gameData');
const assets = new Map();
for (const item of getAllItems('Schematic')) {
    const result = item.Properties?.Result?.ObjectName;
    if (!result?.startsWith("FortAmmoItemDefinition'")) continue;
    const name = result.split("'")[1];
    assets.set(name.toLowerCase(),name);
    assets.set(item.Name.toLowerCase(),name);
}
function ammoAsset(template) {
    const name = String(template).split('.').pop().toLowerCase();
    return assets.get(name) || getItem(template)?.Name || null;
}
module.exports = {ammoAsset};

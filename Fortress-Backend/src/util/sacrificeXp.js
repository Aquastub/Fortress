const {getItem, getTable} = require('./gameData');
// OT6.5 defines the complete sacrifice reward, including the base reward, by item level.
function sacrificeXp(templateId, level = 1) {
    let item = getItem(templateId);
    if (!item?.Properties?.LevelToSacrificeXpHandle && /^Trap\./i.test(templateId))
        item = getItem('Schematic.' + templateId.split('.')[1]);
    const handle = item?.Properties?.LevelToSacrificeXpHandle;
    if (!handle) return null;
    const keys = getTable('XPAccountItemRewards')?.Rows?.[handle.RowName]?.Keys;
    if (!keys?.length) return null;
    const n = Math.max(1, Math.floor(Number(level) || 1));
    const key = keys.find(k => k.Time === n) || (n > keys.at(-1).Time ? keys.at(-1) : null);
    return key ? Math.floor(key.Value) : null;
}
module.exports = {sacrificeXp};

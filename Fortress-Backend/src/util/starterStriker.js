"use strict";

const TEMPLATE = "schematic.assault_auto_t02";
const KEY = "limbo_starter_striker_id";
function isStriker(item) {
    return String(item?.templateId || "").toLowerCase() === TEMPLATE;
}
function protectedId(profile) {
    const items = profile.items || {};
    const saved = profile.stats?.attributes?.[KEY];
    if (typeof saved === "string" && saved) return isStriker(items[saved]) ? saved : null;
    // Old profiles have no grant ID. Insertion order is the best available migration evidence.
    return Object.keys(items).find(id => isStriker(items[id])) || null;
}
function remember(profile) {
    const id = protectedId(profile);
    const stats = profile.stats.attributes;
    if (!id || stats[KEY] === id) return false;
    stats[KEY] = id;
    profile.markModified("stats");
    return true;
}
module.exports = { isStriker, protectedId, remember };
